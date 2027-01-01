#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace AgentEngine
{
    /**
     * 固定 worker 数量的线程池。任务使用 move-only 可调用对象，提交后由后台线程执行。
     * Shutdown()/析构会先排空已提交任务再 join 全部可 join 的 worker；从 worker 内调用时
     * 当前线程无法 join 自身，会被 detach 并由共享状态保证其安全退出；可重复调用。
     */
    class FThreadPool
    {
    public:
        /** WorkerCount 为 0 时使用硬件并发度，至少创建一个 worker。 */
        explicit FThreadPool(std::size_t WorkerCount = 0);
        ~FThreadPool();

        FThreadPool(const FThreadPool&) = delete;
        FThreadPool& operator=(const FThreadPool&) = delete;

        /** 提交任务；线程池已停止或任务为空时返回 false。 */
        bool Submit(std::move_only_function<void()> Task);

        /** 阻塞到队列为空且所有已开始任务结束。 */
        void Drain();

        /** 停止接收新任务，等待队列排空并 join 全部可 join 的 worker；worker 内调用会 detach 当前线程，可重复调用。 */
        void Shutdown();

        [[nodiscard]] bool IsStopped() const noexcept;
        [[nodiscard]] std::size_t WorkerCount() const noexcept;

    private:
        struct State;
        std::shared_ptr<State> SharedState;
    };
}
