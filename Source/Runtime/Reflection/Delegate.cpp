#include "Delegate.h"

#include <cstdio>
#include <mutex>
#include <string_view>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        std::mutex& HandlerMutex()
        {
            static std::mutex Mutex;
            return Mutex;
        }

        FDelegateErrorHandler& HandlerSlot()
        {
            static FDelegateErrorHandler Handler;
            return Handler;
        }

        void DefaultDelegateErrorHandler(const FDelegateErrorContext& Context)
        {
            std::string_view Name = Context.Name.empty() ? std::string_view("delegate") : Context.Name;
            std::fprintf(stderr, "AgentEngine: delegate error in %.*s at slot %zu: %s\n",
                         static_cast<int>(Name.size()), Name.data(), Context.Slot, Context.Message.c_str());
        }
    }

    void SetDelegateErrorHandler(FDelegateErrorHandler Handler)
    {
        std::lock_guard Lock(HandlerMutex());
        HandlerSlot() = std::move(Handler);
    }

    namespace Detail
    {
        void ReportDelegateError(const FDelegateErrorContext& Context,
                                 const FDelegateErrorHandler& InstanceHandler)
        {
            FDelegateErrorHandler Handler = InstanceHandler;
            if (!Handler)
            {
                std::lock_guard Lock(HandlerMutex());
                Handler = HandlerSlot();
            }
            if (Handler)
            {
                try
                {
                    Handler(Context);
                    return;
                }
                catch (...)
                {
                    DefaultDelegateErrorHandler(Context);
                    return;
                }
            }
            DefaultDelegateErrorHandler(Context);
        }
    }
}
