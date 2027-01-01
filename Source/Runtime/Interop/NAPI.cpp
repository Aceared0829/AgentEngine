#include <AgentEngine/Interop/NAPI.h>

#include "NAPI/Internal.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define AGENT_INTEROP_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define AGENT_INTEROP_EXPORT __attribute__((visibility("default")))
#else
#define AGENT_INTEROP_EXPORT
#endif

namespace AgentEngine::Interop
{
    namespace Detail
    {
        napi_value FunctionCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.FunctionEntry)
                    throw std::runtime_error("Missing function description");
                std::size_t Count = CallArgs.Count;
                napi_value* Values = CallArgs.Values;
                const auto& Function = *Data.FunctionEntry;
                const std::size_t Required = Function.RequiredArguments == Function::FullArguments ?
                                                                           Function.Parameters.size() :
                                                                           Function.RequiredArguments;
                while (Count > Required && IsUndefined(Env, Values[Count - 1]))
                    --Count;
                if (Count < Required || Count > Function.Parameters.size())
                    throw std::runtime_error("Argument count mismatch for function '" + Function.Name + "'");
                auto Args = ConvertArguments(Env, *Runtime, Function.Parameters, Count, Values,
                                             Function.ParameterNames);
                auto BorrowGuards = Args.EnterBorrows(Env);
                return ToJS(Env, *Runtime, Function.Invoke(Args.View()));
            });
        }

        napi_value MethodCallback(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.MethodEntry)
                    throw std::runtime_error("Missing method description");
                const auto* NativeMethod = Data.NativeMethod;
                if (!NativeMethod)
                    throw std::runtime_error("Missing native method description");
                auto Prepared = PrepareMethodCall(Env, *Runtime, CallArgs, *Data.TypeEntry,
                                                  *Data.MethodEntry, *NativeMethod, false, Data.NativeType);
                if (NativeMethod->bStatic)
                    return ToJS(Env, *Runtime,
                                Data.MethodEntry->InvokeObject(Runtime->Types, NativeObject{}, Prepared.Args.View()));
                if (Prepared.Instance->ScriptProxy && Data.MethodEntry->InvokeBaseObject)
                    return ToJS(Env, *Runtime,
                                Data.MethodEntry->InvokeBaseObject(Runtime->Types, Prepared.Receiver, Prepared.Args.View()));
                return ToJS(Env, *Runtime,
                            Data.MethodEntry->InvokeObject(Runtime->Types, Prepared.Receiver, Prepared.Args.View()));
            });
        }

        napi_value PropertyGetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.PropertyEntry)
                    throw std::runtime_error("Missing property description");
                const auto* NativeProperty = Data.NativeProperty;
                if (!NativeProperty)
                    throw std::runtime_error("Missing native property description");
                if (NativeProperty->bStatic)
                    return ToJS(Env, *Runtime, Data.PropertyEntry->ReadObject(Runtime->Types, NativeObject{}));
                auto& Record = GetObject(Env, CallArgs.This);
                auto BorrowGuard = EnterBorrowScope(Env, Record.Borrow);
                if (Record.Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                NativeObject Receiver = Record.Native;
                if (Data.NativeType && Receiver.Type != Data.NativeType->NativeType)
                {
                    auto Upcast = Runtime->Types.Types().Upcast(
                        Receiver.Type, Receiver.Pointer, Receiver.ReadOnly, Data.NativeType->NativeType);
                    if (!Upcast)
                        throw Error("INVALID_VALUE", "Class object type mismatch");
                    Receiver.Pointer = Upcast->Address();
                    Receiver.Type = Data.NativeType->NativeType;
                }
                return ToJS(Env, *Runtime, Data.PropertyEntry->ReadObject(Runtime->Types, Receiver));
            });
        }

        napi_value PropertySetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                CallbackArgs CallArgs;
                ReadCallbackArgs(Env, Info, CallArgs);
                ExternalData& Data = *CallArgs.Data;
                auto Runtime = Data.Owner;
                if (!Data.TypeEntry || !Data.PropertyEntry)
                    throw std::runtime_error("Missing property description");
                const auto* NativeProperty = Data.NativeProperty;
                if (!NativeProperty)
                    throw std::runtime_error("Missing native property description");
                if (Data.PropertyEntry->ReadOnly)
                    throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                ObjectRecord* Instance = NativeProperty->bStatic ? nullptr : &GetObject(Env, CallArgs.This);
                if (Instance && Instance->Native.Type != Data.TypeEntry->NativeType)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                if (Instance && Instance->Native.ReadOnly)
                    throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                NativeObject Receiver{};
                if (Instance)
                {
                    Receiver = Instance->Native;
                    Receiver.Owned.reset();
                    Receiver.Lifetime = Instance->Owned;
                    if (Data.NativeType && Receiver.Type != Data.NativeType->NativeType)
                    {
                        auto Upcast = Runtime->Types.Types().Upcast(
                            Receiver.Type, Receiver.Pointer, Receiver.ReadOnly, Data.NativeType->NativeType);
                        if (!Upcast)
                            throw Error("INVALID_VALUE", "Class object type mismatch");
                        Receiver.Pointer = Upcast->Address();
                        Receiver.Type = Data.NativeType->NativeType;
                    }
                }
                if (CallArgs.Count != 1)
                    throw std::runtime_error("Property setter requires one value");
                std::vector<std::shared_ptr<BorrowScope>> ValueBorrows;
                auto Converted = ToNativeWithContext(Env, *Runtime, CallArgs.Values[0], NativeProperty->ValueType,
                                                     "property " + Data.PropertyEntry->Name,
                                                     nullptr, &ValueBorrows);
                if (NativeProperty->bStatic)
                {
                    std::vector<BorrowCallGuard> ValueGuards;
                    ValueGuards.reserve(ValueBorrows.size());
                    for (const auto& Scope : ValueBorrows)
                        if (Scope)
                            ValueGuards.push_back(EnterBorrowScope(Env, Scope));
                    Data.PropertyEntry->WriteObject(Runtime->Types, NativeObject{}, Converted);
                }
                else
                {
                    if (Instance->Disposed || !Instance->Native.Pointer)
                        DisposedError(Env);
                    if (Instance->Native.Type != Data.TypeEntry->NativeType)
                        throw Error("INVALID_VALUE", "Class object type mismatch");
                    if (Instance->Native.ReadOnly)
                        throw std::runtime_error("Property '" + Data.PropertyEntry->Name + "' is read-only");
                    auto ReceiverGuard = EnterBorrowScope(Env, Instance->Borrow);
                    std::vector<BorrowCallGuard> ValueGuards;
                    ValueGuards.reserve(ValueBorrows.size());
                    for (const auto& Scope : ValueBorrows)
                        if (Scope && Scope != Instance->Borrow)
                            ValueGuards.push_back(EnterBorrowScope(Env, Scope));
                    Data.PropertyEntry->WriteObject(Runtime->Types, Receiver, Converted);
                }
                return Undefined(Env);
            });
        }

        napi_value StaticGetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Data = GetCallbackData(Env, Info);
                if (!Data.StaticEntry)
                    throw std::runtime_error("Missing static value description");
                return ToJS(Env, *Data.Owner, Data.StaticEntry->Get(Data.Owner->Types));
            });
        }

        napi_value StaticSetter(napi_env Env, napi_callback_info Info)
        {
            return CallbackResult(Env, Info, [&]() -> napi_value {
                auto& Data = GetCallbackData(Env, Info);
                if (!Data.StaticEntry)
                    throw std::runtime_error("Missing static value description");
                if (Data.StaticEntry->ReadOnly)
                    throw std::runtime_error("Static value '" + Data.StaticEntry->Name + "' is read-only");
                std::size_t Count = 0;
                Check(napi_get_cb_info(Env, Info, &Count, nullptr, nullptr, nullptr), "napi_get_cb_info");
                if (Count != 1)
                    throw std::runtime_error("Static setter requires one value");
                std::vector<napi_value> Values(Count);
                Check(napi_get_cb_info(Env, Info, &Count, Values.data(), nullptr, nullptr),
                      "napi_get_cb_info arguments");
                auto Converted = ToNativeWithContext(Env, *Data.Owner, Values[0], Data.StaticEntry->Type,
                                                     "static value " + Data.StaticEntry->Name);
                Data.StaticEntry->Set(Data.Owner->Types, Converted);
                return Undefined(Env);
            });
        }

        void DefineMethod(napi_env Env, napi_value Object, const std::string& Name,
                          const std::shared_ptr<Runtime>& Runtime, const TypeExport* Type, const Method* Method,
                          const TypeInfo* NativeType, const MethodInfo* NativeMethod)
        {
            ExternalData* Data = MakeData(Runtime, nullptr, Type, Method);
            Data->NativeType = NativeType;
            Data->NativeMethod = NativeMethod;
            napi_value Callback;
            napi_callback CallbackFunction = Method->Async ? AsyncMethodCallback : MethodCallback;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), CallbackFunction, Data, &Callback),
                  "napi_create_function method");
            OwnCallbackData(Env, Callback, Data);
            napi_property_descriptor Descriptor{Name.c_str(), nullptr, nullptr, nullptr, nullptr,
                                                Callback, napi_enumerable, nullptr};
            Check(napi_define_properties(Env, Object, 1, &Descriptor), "napi_define_properties method");
        }

        void DefineAccessor(napi_env Env, napi_value Object, const std::string& Name,
                            napi_value Getter, napi_value Setter)
        {
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value ObjectConstructor = GetProperty(Env, Global, "Object");
            napi_value DefineProperty = GetProperty(Env, ObjectConstructor, "defineProperty");
            napi_value Descriptor;
            Check(napi_create_object(Env, &Descriptor), "napi_create_object accessor descriptor");
            SetProperty(Env, Descriptor, "get", Getter);
            if (Setter)
                SetProperty(Env, Descriptor, "set", Setter);
            napi_value Enumerable;
            Check(napi_get_boolean(Env, true, &Enumerable), "napi_get_boolean");
            SetProperty(Env, Descriptor, "enumerable", Enumerable);
            napi_value Configurable;
            Check(napi_get_boolean(Env, false, &Configurable), "napi_get_boolean");
            SetProperty(Env, Descriptor, "configurable", Configurable);
            napi_value Args[3] = {Object, String(Env, Name), Descriptor};
            Check(napi_call_function(Env, ObjectConstructor, DefineProperty, 3, Args, nullptr),
                  "napi_call_function Object.defineProperty");
        }

        void DefineProperty(napi_env Env, napi_value Object, const std::string& Name,
                            const std::shared_ptr<Runtime>& Runtime, const TypeExport* Type,
                            const Property* Property, const TypeInfo* NativeType,
                            const PropertyInfo* NativeProperty)
        {
            ExternalData* GetterData = MakeData(Runtime, nullptr, Type, nullptr, Property);
            GetterData->NativeType = NativeType;
            GetterData->NativeProperty = NativeProperty;
            napi_value Getter;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), PropertyGetter, GetterData, &Getter),
                  "napi_create_function property getter");
            OwnCallbackData(Env, Getter, GetterData);
            napi_value Setter = nullptr;
            if (!Property->ReadOnly)
            {
                ExternalData* SetterData = MakeData(Runtime, nullptr, Type, nullptr, Property);
                SetterData->NativeType = NativeType;
                SetterData->NativeProperty = NativeProperty;
                Check(napi_create_function(Env, Name.c_str(), Name.size(), PropertySetter, SetterData, &Setter),
                      "napi_create_function property setter");
                OwnCallbackData(Env, Setter, SetterData);
            }
            DefineAccessor(Env, Object, Name, Getter, Setter);
        }

        void DefineStatic(napi_env Env, napi_value Object, const StaticValue& Value,
                          const std::shared_ptr<Runtime>& Runtime)
        {
            const auto Dot = Value.Name.rfind('.');
            const auto Name = Value.Name.substr(Dot == std::string::npos ? 0 : Dot + 1);
            ExternalData* GetterData = MakeData(Runtime, nullptr, nullptr, nullptr, nullptr, &Value);
            napi_value Getter;
            Check(napi_create_function(Env, Name.c_str(), Name.size(), StaticGetter, GetterData, &Getter),
                  "napi_create_function static getter");
            OwnCallbackData(Env, Getter, GetterData);
            napi_value Setter = nullptr;
            if (!Value.ReadOnly)
            {
                ExternalData* SetterData = MakeData(Runtime, nullptr, nullptr, nullptr, nullptr, &Value);
                Check(napi_create_function(Env, Name.c_str(), Name.size(), StaticSetter, SetterData, &Setter),
                      "napi_create_function static setter");
                OwnCallbackData(Env, Setter, SetterData);
            }
            DefineAccessor(Env, Object, Name, Getter, Setter);
        }

        napi_value InstallType(napi_env Env, const std::shared_ptr<Runtime>& Runtime, const TypeExport& Export)
        {
            const auto* Native = RequireType(*Runtime, Export.NativeType);
            if (Export.Kind == TypeKind::Enum)
            {
                napi_value Object;
                Check(napi_create_object(Env, &Object), "napi_create_object enum");
                for (const auto& Entry : Native->EnumEntries)
                {
                    napi_value Name = String(Env, Entry.Name);
                    napi_property_descriptor Descriptor{Entry.Name.c_str(), nullptr, nullptr, nullptr,
                                                        nullptr, Name, napi_enumerable, nullptr};
                    Check(napi_define_properties(Env, Object, 1, &Descriptor),
                          "napi_define_properties enum");
                }
                return Object;
            }
            if (Export.Kind == TypeKind::Struct)
            {
                napi_value Object;
                Check(napi_create_object(Env, &Object), "napi_create_object struct");
                for (const auto& Method : Export.Methods)
                {
                    const auto* NativeMethod = FindMethod(*Runtime, Native, Method.NativeName, Method.Signature);
                    if (NativeMethod && NativeMethod->bStatic)
                    {
                        if (!Method.InvokeObject)
                            throw std::runtime_error("Static struct method has no object invoke adapter");
                        DefineMethod(Env, Object, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
                    }
                }
                for (const auto& Property : Export.Properties)
                {
                    const auto* NativeProperty = FindProperty(*Runtime, Native, Property.NativeName);
                    if (NativeProperty && NativeProperty->bStatic)
                    {
                        if (!Property.ReadObject)
                            throw std::runtime_error("Static struct property has no object accessor");
                        DefineProperty(Env, Object, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
                    }
                }
                return Object;
            }

            ExternalData* Data = MakeData(Runtime, nullptr, &Export);
            Data->NativeType = Native;
            napi_value Constructor;
            Check(napi_create_function(Env, Export.Name.c_str(), Export.Name.size(), ConstructCallback,
                                       Data, &Constructor), "napi_create_function constructor");
            OwnCallbackData(Env, Constructor, Data);
            napi_value Prototype;
            Check(napi_create_object(Env, &Prototype), "napi_create_object prototype");
            SetProperty(Env, Prototype, "constructor", Constructor);
            napi_property_descriptor DisposeDescriptor{"dispose", nullptr, DisposeCallback, nullptr, nullptr,
                                                       nullptr, napi_enumerable, nullptr};
            Check(napi_define_properties(Env, Prototype, 1, &DisposeDescriptor),
                  "napi_define_properties dispose");
            napi_value Global;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value Symbol = GetProperty(Env, Global, "Symbol");
            napi_value DisposeSymbol = GetProperty(Env, Symbol, "dispose");
            if (!IsUndefined(Env, DisposeSymbol))
            {
                napi_property_descriptor Descriptor{nullptr, DisposeSymbol, DisposeCallback, nullptr, nullptr,
                                                    nullptr, napi_default, nullptr};
                Check(napi_define_properties(Env, Prototype, 1, &Descriptor),
                      "napi_define_properties Symbol.dispose");
            }
            for (const auto& Method : Export.Methods)
            {
                const auto* NativeMethod = FindMethod(*Runtime, Native, Method.NativeName, Method.Signature);
                if (NativeMethod && NativeMethod->bStatic)
                    DefineMethod(Env, Constructor, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
                else
                    DefineMethod(Env, Prototype, Method.Name, Runtime, &Export, &Method, Native, NativeMethod);
            }
            for (const auto& Property : Export.Properties)
            {
                const auto* NativeProperty = FindProperty(*Runtime, Native, Property.NativeName);
                if (NativeProperty && NativeProperty->bStatic)
                    DefineProperty(Env, Constructor, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
                else
                    DefineProperty(Env, Prototype, Property.Name, Runtime, &Export, &Property, Native, NativeProperty);
            }

            // 基类成员直接安装到派生原型，调用时把接收者向上转换到声明成员的原生类型。
            std::unordered_set<std::string> InstanceProperties, StaticProperties;
            std::unordered_set<std::string> InstanceMethods, StaticMethods;
            for (const auto& Property : Export.Properties)
            {
                const auto* NativeProperty = FindProperty(*Runtime, Native, Property.NativeName);
                if (NativeProperty && NativeProperty->bStatic)
                    StaticProperties.insert(Property.Name);
                else
                    InstanceProperties.insert(Property.Name);
            }
            for (const auto& Method : Export.Methods)
            {
                const auto* NativeMethod = FindMethod(*Runtime, Native, Method.NativeName, Method.Signature);
                if (NativeMethod && NativeMethod->bStatic)
                    StaticMethods.insert(Method.Name);
                else
                    InstanceMethods.insert(Method.Name);
            }
            std::unordered_set<const TypeInfo*> VisitedBases;
            std::function<void(const TypeInfo*)> InheritMembers = [&](const TypeInfo* Base)
            {
                if (!Base || !VisitedBases.insert(Base).second)
                    return;
                const TypeExport* BaseExport = FindExport(*Runtime, Base);
                if (!BaseExport)
                    return;
                for (const auto& BaseProperty : BaseExport->Properties)
                {
                    const auto* NativeProperty = FindProperty(*Runtime, Base, BaseProperty.NativeName);
                    if (!NativeProperty)
                        continue;
                    auto& Names = NativeProperty->bStatic ? StaticProperties : InstanceProperties;
                    if (!Names.insert(BaseProperty.Name).second)
                        continue;
                    DefineProperty(Env, NativeProperty->bStatic ? Constructor : Prototype,
                                   BaseProperty.Name, Runtime, &Export, &BaseProperty, Base, NativeProperty);
                }
                for (const auto& BaseMethod : BaseExport->Methods)
                {
                    const auto* NativeMethod = FindMethod(*Runtime, Base, BaseMethod.NativeName,
                                                          BaseMethod.Signature);
                    if (!NativeMethod)
                        continue;
                    auto& Names = NativeMethod->bStatic ? StaticMethods : InstanceMethods;
                    if (!Names.insert(BaseMethod.Name).second)
                        continue;
                    DefineMethod(Env, NativeMethod->bStatic ? Constructor : Prototype, BaseMethod.Name,
                                 Runtime, &Export, &BaseMethod, Base, NativeMethod);
                }
                for (const auto& BaseOfBase : Base->Bases)
                    InheritMembers(Runtime->Types.Find(BaseOfBase.Name));
            };
            for (const auto& Base : Native->Bases)
                InheritMembers(Runtime->Types.Find(Base.Name));

            SetProperty(Env, Constructor, "prototype", Prototype);
            Check(napi_create_reference(Env, Constructor, 0, &Runtime->Constructors[Native->Name]),
                  "napi_create_reference type");
            return Constructor;
        }

        void SetPrototypeOf(napi_env Env, napi_value Object, napi_value Prototype)
        {
            napi_value Global = nullptr;
            Check(napi_get_global(Env, &Global), "napi_get_global");
            napi_value ObjectConstructor = GetProperty(Env, Global, "Object");
            napi_value SetPrototype = GetProperty(Env, ObjectConstructor, "setPrototypeOf");
            napi_value Args[2] = {Object, Prototype};
            Check(napi_call_function(Env, ObjectConstructor, SetPrototype, 2, Args, nullptr),
                  "Object.setPrototypeOf");
        }

        void SetExport(napi_env Env, napi_value Exports, const std::string& Name, napi_value Value)
        {
            std::size_t Begin = 0;
            napi_value Parent = Exports;
            while (true)
            {
                const auto Dot = Name.find('.', Begin);
                const auto Part = Name.substr(Begin, Dot == std::string::npos ? std::string::npos : Dot - Begin);
                if (Dot == std::string::npos)
                {
                    if (HasOwn(Env, Parent, Part))
                        throw std::runtime_error("Duplicate JS export '" + Name + "'");
                    SetProperty(Env, Parent, Part, Value);
                    return;
                }
                napi_value Next = HasOwn(Env, Parent, Part) ? GetProperty(Env, Parent, Part) : Undefined(Env);
                if (IsUndefined(Env, Next))
                {
                    Check(napi_create_object(Env, &Next), "napi_create_object namespace");
                    SetProperty(Env, Parent, Part, Next);
                }
                const auto Kind = KindOf(Env, Next);
                if (Kind != napi_object && Kind != napi_function)
                    throw std::runtime_error("JS export namespace conflict at '" + Name + "'");
                Parent = Next;
                Begin = Dot + 1;
            }
        }
    }

    AGENT_INTEROP_EXPORT RegistrationResult Export(Registry& Source, napi_env Env, napi_value* Exports)
    {
        using namespace Detail;
        try
        {
            if (!Env || !Exports)
                return std::unexpected("Invalid N-API export arguments");
            auto Hub = GetOrCreateEnvTypeHub(Env);
            if (!Hub)
                throw std::runtime_error("Failed to create EnvTypeHub");
            if (auto Merged = Hub->Merge(Source); !Merged)
                throw std::runtime_error("Failed to merge module types: " + Merged.error());
            auto RuntimeState = std::make_shared<Runtime>(Source, Hub);
            RuntimeState->Env = Env;
            RuntimeState->Thread = std::this_thread::get_id();
            RuntimeState->RegisterEnvironmentCleanup();
            RuntimeState->Dispatcher = CreateScriptDispatcher(Env);
            Hub->AddRuntime(RuntimeState);
            WrapTyped(Env, *Exports, new ModuleData(RuntimeState), FinalizeModule,
                      "napi_wrap exports");
            ExportDelegateClasses(Env, Exports, RuntimeState);
            for (const auto& Type : RuntimeState->ModuleTypes.TypeExports())
                SetExport(Env, *Exports, Type.Name, InstallType(Env, RuntimeState, Type));
            // 所有类型安装完成后补上构造器/原型的继承链，支持跨模块 instanceof 与静态成员查找。
            for (const auto& Type : RuntimeState->ModuleTypes.TypeExports())
            {
                if (Type.Kind != TypeKind::Class)
                    continue;
                const TypeInfo* Native = RequireType(*RuntimeState, Type.NativeType);
                if (!Native || Native->Bases.empty())
                    continue;
                const TypeInfo* Base = RuntimeState->Types.Find(Native->Bases[0].Name);
                if (!Base)
                    continue;
                NapiReference BaseConstructor;
                if (auto It = RuntimeState->Constructors.find(Base->Name); It != RuntimeState->Constructors.end())
                    BaseConstructor = NapiReference{Env, It->second};
                else
                    BaseConstructor = Hub->FindConstructor(Base->Name);
                if (!BaseConstructor)
                    continue;
                napi_value BaseFunction = nullptr;
                Check(napi_get_reference_value(BaseConstructor.Env, BaseConstructor.Reference, &BaseFunction),
                      "napi_get_reference_value base constructor");
                napi_value DerivedFunction = nullptr;
                Check(napi_get_reference_value(Env, RuntimeState->Constructors[Native->Name], &DerivedFunction),
                      "napi_get_reference_value derived constructor");
                napi_value BasePrototype = GetProperty(Env, BaseFunction, "prototype");
                napi_value DerivedPrototype = GetProperty(Env, DerivedFunction, "prototype");
                SetPrototypeOf(Env, DerivedFunction, BaseFunction);
                SetPrototypeOf(Env, DerivedPrototype, BasePrototype);
            }
            for (const auto& Function : RuntimeState->ModuleTypes.Functions())
            {
                ExternalData* Data = MakeData(RuntimeState, &Function);
                napi_value Callback;
                Check(napi_create_function(Env, Function.Name.c_str(), Function.Name.size(),
                                           FunctionCallback, Data, &Callback), "napi_create_function export");
                OwnCallbackData(Env, Callback, Data);
                SetExport(Env, *Exports, Function.Name, Callback);
            }
            for (const auto& Function : RuntimeState->ModuleTypes.AsyncFunctions())
            {
                ExternalData* Data = MakeData(RuntimeState, nullptr);
                Data->AsyncFunctionEntry = &Function;
                napi_value Callback;
                Check(napi_create_function(Env, Function.Name.c_str(), Function.Name.size(),
                                           AsyncFunctionCallback, Data, &Callback),
                      "napi_create_function async export");
                OwnCallbackData(Env, Callback, Data);
                SetExport(Env, *Exports, Function.Name, Callback);
            }
            for (const auto& Value : RuntimeState->ModuleTypes.StaticValues())
            {
                // Define on the final path component while preserving nested namespaces.
                const auto Dot = Value.Name.rfind('.');
                napi_value Parent = *Exports;
                if (Dot != std::string::npos)
                {
                    const auto Path = Value.Name.substr(0, Dot);
                    std::size_t Begin = 0;
                    while (true)
                    {
                        const auto End = Path.find('.', Begin);
                        const auto Part = Path.substr(Begin, End == std::string::npos ? std::string::npos : End - Begin);
                        napi_value Next = HasOwn(Env, Parent, Part) ? GetProperty(Env, Parent, Part) : Undefined(Env);
                        if (IsUndefined(Env, Next))
                        {
                            Check(napi_create_object(Env, &Next), "napi_create_object static namespace");
                            SetProperty(Env, Parent, Part, Next);
                        }
                        Parent = Next;
                        if (End == std::string::npos)
                            break;
                        Begin = End + 1;
                    }
                }
                if (HasOwn(Env, Parent, Value.Name.substr(Dot == std::string::npos ? 0 : Dot + 1)))
                    throw std::runtime_error("Duplicate JS static export '" + Value.Name + "'");
                DefineStatic(Env, Parent, Value, RuntimeState);
            }
            return {};
        }
        catch (const Error& StructuredError)
        {
            ThrowJsError(Env, StructuredError.Code, StructuredError.what());
            return std::unexpected(StructuredError.what());
        }
        catch (const std::exception& Exception)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", Exception.what());
            return std::unexpected(Exception.what());
        }
        catch (...)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", "Unknown C++ exception during Interop export");
            return std::unexpected("Unknown C++ exception during Interop export");
        }
    }
}
