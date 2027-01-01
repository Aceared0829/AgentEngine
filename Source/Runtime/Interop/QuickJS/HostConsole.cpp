#include "HostInternal.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace AgentEngine::Interop::QuickJS
{
    Host::Impl* OwnerFromFunctionData(JSContext* Context, JSValue* FunctionData)
    {
        if (!FunctionData)
            return nullptr;
        std::int64_t Raw = 0;
        if (JS_ToBigInt64(Context, &Raw, FunctionData[0]) < 0)
        {
            JS_FreeValue(Context, JS_GetException(Context));
            return nullptr;
        }
        return reinterpret_cast<Host::Impl*>(static_cast<std::uintptr_t>(Raw));
    }

    void Host::Impl::Log(ELogLevel Level, std::string_view Category, std::string_view Message)
    {
        if (Options.Logger)
        {
            Options.Logger->Log(Level, Category, Message);
            if (Options.LogSink &&
                static_cast<std::uint8_t>(Level) >=
                    static_cast<std::uint8_t>(Options.Logger->MinimumLevel()))
            {
                FLogRecord Record;
                Record.Level = Level;
                Record.Category.assign(Category);
                Record.Message.assign(Message);
                Record.Timestamp = std::chrono::system_clock::now();
                Record.Thread = std::this_thread::get_id();
                try
                {
                    Options.LogSink(Record);
                }
                catch (...)
                {
                    std::fprintf(stderr, "FLogger sink threw while handling level %s\n",
                                 ToString(Level));
                }
            }
            return;
        }
        if (Logger)
            Logger->Log(Level, Category, Message);
    }

    void Host::Impl::InstallConsole(JSContext* Ctx)
    {
        JSValue Global = JS_GetGlobalObject(Ctx);
        JSValue Console = JS_NewObject(Ctx);
        JSValue OwnerValue = JS_NewBigInt64(
            Ctx, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this)));
        struct FEntry
        {
            const char* Name;
            int Magic;
        };
        static constexpr FEntry Entries[] = {
            {"debug", 0}, {"log", 1}, {"info", 2}, {"warn", 3}, {"error", 4}};
        for (const FEntry& Entry : Entries)
        {
            JSValue Data[1] = {OwnerValue};
            JSValue Function = JS_NewCFunctionData(Ctx, &ConsoleFunction, 1, Entry.Magic, 1, Data);
            JS_SetPropertyStr(Ctx, Console, Entry.Name, Function);
        }
        JS_FreeValue(Ctx, OwnerValue);
        JS_SetPropertyStr(Ctx, Global, "console", Console);
        JS_FreeValue(Ctx, Global);
    }

    JSValue ConsoleFunction(JSContext* Context, JSValueConst, int ArgCount,
                            JSValueConst* Args, int Magic, JSValue* FunctionData)
    {
        Host::Impl* Owner = OwnerFromFunctionData(Context, FunctionData);
        if (!Owner)
            return JS_UNDEFINED;
        std::string Message;
        for (int Index = 0; Index < ArgCount; ++Index)
        {
            if (Index != 0)
                Message.push_back(' ');
            const char* Text = JS_ToCString(Context, Args[Index]);
            if (Text)
            {
                Message += Text;
                JS_FreeCString(Context, Text);
            }
            else
            {
                JS_FreeValue(Context, JS_GetException(Context));
                Message += "<unprintable>";
            }
        }
        ELogLevel Level = ELogLevel::Info;
        switch (Magic)
        {
            case 0: Level = ELogLevel::Debug; break;
            case 1: Level = ELogLevel::Info; break;
            case 2: Level = ELogLevel::Info; break;
            case 3: Level = ELogLevel::Warn; break;
            case 4: Level = ELogLevel::Error; break;
            default: break;
        }
        Owner->Log(Level, "console", Message);
        return JS_UNDEFINED;
    }
}
