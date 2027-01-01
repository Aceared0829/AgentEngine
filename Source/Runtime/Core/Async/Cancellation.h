#pragma once

#include <AgentEngine/Reflection/Delegate.h>

#include <functional>
#include <memory>

namespace AgentEngine
{
    class FCancellationSource;

    /**
     * 可复制的取消令牌。所有副本共享同一取消状态；回调注册与取消均可跨线程调用。
     * 默认构造的令牌不会取消，注册回调返回无效句柄。
     */
    class FCancellationToken
    {
    public:
        FCancellationToken() = default;

        /** 查询共享状态是否已取消；默认令牌始终返回 false。 */
        [[nodiscard]] bool IsCancelled() const noexcept;

        /**
         * 注册取消回调并返回句柄。令牌已取消时立即同步触发回调并返回无效句柄；
         * 回调抛出的异常会被隔离，不会阻止其他回调执行。
         */
        [[nodiscard]] FDelegateHandle Register(std::function<void()> Callback) const;

        /**
         * 注销由本令牌注册的回调并作废句柄。返回是否移除了活动注册项；
         * 对默认令牌、无效/已作废句柄或已取消令牌调用均安全且幂等。
         */
        bool Unregister(FDelegateHandle Handle);

    private:
        struct FState;
        explicit FCancellationToken(std::shared_ptr<FState> InState) noexcept;

        std::shared_ptr<FState> State;
        friend class FCancellationSource;
    };

    /** 取消源：创建令牌并在需要时触发一次性取消。源析构时也会触发取消。 */
    class FCancellationSource
    {
    public:
        FCancellationSource();
        ~FCancellationSource();

        FCancellationSource(const FCancellationSource&) = delete;
        FCancellationSource& operator=(const FCancellationSource&) = delete;

        [[nodiscard]] FCancellationToken Token() const noexcept;
        [[nodiscard]] bool IsCancelled() const noexcept;
        /** 幂等取消；在锁外依次调用已注册回调。 */
        void Cancel() noexcept;

    private:
        std::shared_ptr<FCancellationToken::FState> State;
    };
}
