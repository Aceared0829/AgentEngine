#pragma once

#include <memory>

// QuickJS-NG 的 N-API 覆盖同步接口；这里补齐 AgentEngine 使用的线程安全函数
// 与异步工作接口，由内嵌宿主的 Pump/Tick 驱动完成回调。
#ifdef __cplusplus
extern "C" {
#endif

typedef struct napi_threadsafe_function__* napi_threadsafe_function;
typedef struct napi_async_work__* napi_async_work;

typedef void(NAPI_CDECL* napi_threadsafe_function_call_js)(napi_env env, napi_value js_callback,
                                                           void* context, void* data);
typedef enum { napi_tsfn_release, napi_tsfn_abort } napi_threadsafe_function_release_mode;
typedef enum { napi_tsfn_nonblocking, napi_tsfn_blocking } napi_threadsafe_function_call_mode;
typedef void(NAPI_CDECL* napi_async_execute_callback)(napi_env env, void* data);
typedef void(NAPI_CDECL* napi_async_complete_callback)(napi_env env, napi_status status, void* data);

typedef void(NAPI_CDECL* napi_cleanup_hook)(void* arg);

NAPI_EXTERN napi_status NAPI_CDECL napi_type_tag_object(
    napi_env env, napi_value value, const napi_type_tag* type_tag);
NAPI_EXTERN napi_status NAPI_CDECL napi_check_object_type_tag(
    napi_env env, napi_value value, const napi_type_tag* type_tag, bool* result);
NAPI_EXTERN napi_status NAPI_CDECL napi_add_env_cleanup_hook(
    napi_env env, napi_cleanup_hook fun, void* arg);
NAPI_EXTERN napi_status NAPI_CDECL napi_remove_env_cleanup_hook(
    napi_env env, napi_cleanup_hook fun, void* arg);
NAPI_EXTERN napi_status NAPI_CDECL napi_create_threadsafe_function(
    napi_env env, napi_value func, napi_value async_resource, napi_value async_resource_name,
    size_t max_queue_size, size_t initial_thread_count, void* thread_finalize_data,
    napi_finalize thread_finalize_cb, void* context, napi_threadsafe_function_call_js call_js_cb,
    napi_threadsafe_function* result);
NAPI_EXTERN napi_status NAPI_CDECL napi_call_threadsafe_function(
    napi_threadsafe_function func, void* data, napi_threadsafe_function_call_mode mode);
NAPI_EXTERN napi_status NAPI_CDECL napi_unref_threadsafe_function(
    napi_env env, napi_threadsafe_function func);
NAPI_EXTERN napi_status NAPI_CDECL napi_create_async_work(
    napi_env env, napi_value async_resource, napi_value async_resource_name,
    napi_async_execute_callback execute, napi_async_complete_callback complete, void* data,
    napi_async_work* result);
NAPI_EXTERN napi_status NAPI_CDECL napi_queue_async_work(napi_env env, napi_async_work work);
NAPI_EXTERN napi_status NAPI_CDECL napi_delete_async_work(napi_env env, napi_async_work work);

#ifdef __cplusplus
}

namespace AgentEngine
{
    class FThreadPool;
}

namespace AgentEngine::Interop::QuickJS
{
    /** 为某个 napi_env 注入共享线程池；未注入时该 env 会按需创建自有线程池。 */
    void AttachEnvThreadPool(napi_env Env, std::shared_ptr<AgentEngine::FThreadPool> Pool);
    /** 处理该 env 自己的 TSFN 调用与异步工作完成回调；返回是否处理了事件。 */
    bool PumpEnv(napi_env Env);
    /** 取消该 env 的剩余事件、等待任务结束并释放 EnvEventLoop。 */
    void ShutdownEnv(napi_env Env);
}
#endif
