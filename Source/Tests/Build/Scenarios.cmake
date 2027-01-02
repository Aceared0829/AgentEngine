function(run)
    execute_process(COMMAND ${ARGN}
        RESULT_VARIABLE Status OUTPUT_VARIABLE Out ERROR_VARIABLE Err)
    if(NOT Status EQUAL 0)
        message(FATAL_ERROR "Command failed (${Status}): ${ARGN}\n${Out}\n${Err}")
    endif()
    set(Out "${Out}" PARENT_SCOPE)
    set(Err "${Err}" PARENT_SCOPE)
endfunction()

function(scan_cache_signature directory out_var)
    file(GLOB Entries "${directory}/*.json")
    list(SORT Entries COMPARE STRING)
    set(Lines "")
    foreach(Entry IN LISTS Entries)
        file(TIMESTAMP "${Entry}" Stamp "%s")
        string(APPEND Lines "${Entry}=${Stamp}\n")
    endforeach()
    set("${out_var}" "${Lines}" PARENT_SCOPE)
endfunction()

if(NOT DEFINED AGENT_SOURCE_DIR OR NOT DEFINED HOST_TOOL OR NOT DEFINED TEST_ROOT)
    message(FATAL_ERROR "AGENT_SOURCE_DIR, HOST_TOOL and TEST_ROOT are required")
endif()

file(REMOVE_RECURSE "${TEST_ROOT}")
set(Fixture "${TEST_ROOT}/Fixture")
file(MAKE_DIRECTORY "${TEST_ROOT}")
file(COPY "${AGENT_SOURCE_DIR}/Source/Tests/Build/Fixture/." DESTINATION "${Fixture}")

set(Common
    -G Ninja
    "-DAGENT_SOURCE_DIR=${AGENT_SOURCE_DIR}"
    "-DAGENT_HOST_TOOL=${HOST_TOOL}"
    "-DAGENT_HOST_TOOL_RUNNER=${TOOL_RUNNER}")

# 干净构建，同时验证共享生成头的跨目标并行消费。
run(cmake -S "${Fixture}" -B "${TEST_ROOT}/debug" ${Common} -DCMAKE_BUILD_TYPE=Debug
    -DAGENT_ENABLE_REFLECTION_CACHE=ON)
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
set(DebugGenerated "${TEST_ROOT}/debug/Generated/Reflection/Owner/Debug/src/Owner.reflection.generated.cpp")
set(DebugHeader "${TEST_ROOT}/debug/Generated/Reflection/Owner/Debug/include/Owner/Shared.generated.h")
if(NOT EXISTS "${DebugGenerated}" OR NOT EXISTS "${DebugHeader}")
    message(FATAL_ERROR "Debug clean build did not publish all generated outputs")
endif()
set(DebugCache "${TEST_ROOT}/debug/Generated/Reflection/Owner/Debug/cache")
file(GLOB DebugCacheEntries "${DebugCache}/*.json")
if(NOT DebugCacheEntries)
    message(FATAL_ERROR "Reflection scan cache was not written to ${DebugCache}")
endif()
run("${TEST_ROOT}/debug/Consumer")

# 输入未变时跳过生成，生成产物时间戳保持不变。
file(TIMESTAMP "${DebugGenerated}" Before "%s")
run(cmake -E sleep 1.1)
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
file(TIMESTAMP "${DebugGenerated}" After "%s")
if(NOT Before STREQUAL After)
    message(FATAL_ERROR "Unchanged inputs rewrote the generated source")
endif()

# 删掉戳和生成源后强制重跑扫描：命中缓存时不重写 cache 条目，输出保持一致。
scan_cache_signature("${DebugCache}" CacheBeforeHit)
file(READ "${DebugGenerated}" BeforeHitText)
file(REMOVE "${DebugGenerated}.stamp" "${DebugGenerated}")
run(cmake -E sleep 1.1)
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
if(NOT EXISTS "${DebugGenerated}")
    message(FATAL_ERROR "Cache-hit rebuild did not restore generated source")
endif()
file(READ "${DebugGenerated}" AfterHitText)
scan_cache_signature("${DebugCache}" CacheAfterHit)
if(NOT BeforeHitText STREQUAL AfterHitText)
    message(FATAL_ERROR "Cache hit changed generated source")
endif()
if(NOT CacheBeforeHit STREQUAL CacheAfterHit)
    message(FATAL_ERROR "Warm scan rewrote the cache instead of hitting it")
endif()
file(GLOB CacheTemps "${DebugCache}/*.tmp-*")
if(CacheTemps)
    message(FATAL_ERROR "Scan cache left temporary files: ${CacheTemps}")
endif()

# 删除单个生成头后，Ninja 应自动恢复它。
file(REMOVE "${DebugHeader}")
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
if(NOT EXISTS "${DebugHeader}")
    message(FATAL_ERROR "Deleted generated header was not restored")
endif()

# Release 使用独立产物和条件编译分支。
run(cmake -S "${Fixture}" -B "${TEST_ROOT}/release" ${Common} -DCMAKE_BUILD_TYPE=Release)
run(cmake --build "${TEST_ROOT}/release" --parallel 8)
set(ReleaseGenerated "${TEST_ROOT}/release/Generated/Reflection/Owner/Release/src/Owner.reflection.generated.cpp")
file(READ "${DebugGenerated}" DebugText)
file(READ "${ReleaseGenerated}" ReleaseText)
string(FIND "${DebugText}" "Fixture::DebugOnly" DebugIndex)
string(FIND "${DebugText}" "Fixture::ReleaseOnly" DebugWrongIndex)
string(FIND "${ReleaseText}" "Fixture::ReleaseOnly" ReleaseIndex)
string(FIND "${ReleaseText}" "Fixture::DebugOnly" ReleaseWrongIndex)
if(DebugIndex EQUAL -1 OR NOT DebugWrongIndex EQUAL -1 OR
   ReleaseIndex EQUAL -1 OR NOT ReleaseWrongIndex EQUAL -1)
    message(FATAL_ERROR "Debug/Release conditional exports were not isolated")
endif()

# 间接头文件变化触发重新生成，并移除不再有效的声明。
file(READ "${Fixture}/Detail.h" Detail)
string(REPLACE "#define FIXTURE_VALUE 1" "#define FIXTURE_VALUE 0" Detail "${Detail}")
file(WRITE "${Fixture}/Detail.h" "${Detail}")
scan_cache_signature("${DebugCache}" CacheBeforeEdit)
run(cmake -E sleep 1.1)
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
scan_cache_signature("${DebugCache}" CacheAfterEdit)
if(CacheBeforeEdit STREQUAL CacheAfterEdit)
    message(FATAL_ERROR "Header change did not invalidate the scan cache")
endif()
file(READ "${DebugGenerated}" UpdatedText)
string(FIND "${UpdatedText}" "Fixture::Enabled" EnabledIndex)
if(NOT EnabledIndex EQUAL -1)
    message(FATAL_ERROR "Indirect header change did not update generated metadata")
endif()

# 作为子目录嵌入时 sanitizer/警告开关必须被忽略，宿主可正常链接。
set(EmbedFixture "${TEST_ROOT}/EmbedFixture")
file(COPY "${AGENT_SOURCE_DIR}/Source/Tests/Build/EmbedFixture/." DESTINATION "${EmbedFixture}")
run(cmake -S "${EmbedFixture}" -B "${TEST_ROOT}/embed-sanitizers" -G Ninja
    "-DAGENT_SOURCE_DIR=${AGENT_SOURCE_DIR}"
    -DAGENT_ENABLE_SANITIZERS=ON -DAGENT_ENABLE_WARNINGS=ON)
run(cmake --build "${TEST_ROOT}/embed-sanitizers" --parallel 8)
run("${TEST_ROOT}/embed-sanitizers/Consumer")

# 关闭缓存后重跑扫描，不应重新创建 cache 目录。
file(REMOVE_RECURSE "${DebugCache}")
file(REMOVE "${DebugGenerated}")
run(cmake -S "${Fixture}" -B "${TEST_ROOT}/debug" ${Common} -DCMAKE_BUILD_TYPE=Debug
    -DAGENT_ENABLE_REFLECTION_CACHE=OFF)
file(REMOVE "${DebugGenerated}.stamp")
run(cmake --build "${TEST_ROOT}/debug" --parallel 8)
if(EXISTS "${DebugCache}")
    message(FATAL_ERROR "AGENT_ENABLE_REFLECTION_CACHE=OFF still wrote ${DebugCache}")
endif()
if(NOT EXISTS "${DebugGenerated}")
    message(FATAL_ERROR "Cache-disabled rebuild did not restore generated source")
endif()

message(STATUS "Reflection build scenarios passed")
