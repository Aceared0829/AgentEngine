if(NOT DEFINED DOTNET OR NOT DEFINED TOOL OR NOT DEFINED RESOURCE OR NOT DEFINED INCLUDE OR NOT DEFINED TEST_ROOT)
    message(FATAL_ERROR "DOTNET, TOOL, RESOURCE, INCLUDE and TEST_ROOT are required")
endif()

function(run_scan expected out_var err_var)
    execute_process(COMMAND ${ARGN}
        RESULT_VARIABLE Status OUTPUT_VARIABLE Out ERROR_VARIABLE Err)
    if(NOT Status EQUAL expected)
        message(FATAL_ERROR "Expected exit ${expected}, got ${Status}\n${Out}\n${Err}")
    endif()
    set(${out_var} "${Out}" PARENT_SCOPE)
    set(${err_var} "${Err}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${TEST_ROOT}")
file(MAKE_DIRECTORY "${TEST_ROOT}")
file(WRITE "${TEST_ROOT}/A.h"
    "#include <AgentEngine/Reflection/Annotations.h>\nAGENT_FUNCTION(TSExport) int A(int Value);\n")
file(WRITE "${TEST_ROOT}/B.h"
    "#include <AgentEngine/Reflection/Annotations.h>\nAGENT_FUNCTION(TSExport) int B(int Value);\n")

foreach(Run IN ITEMS 1 2)
    file(MAKE_DIRECTORY "${TEST_ROOT}/run${Run}")
    run_scan(0 Out Err
        "${DOTNET}" "${TOOL}"
        --header "${TEST_ROOT}/A.h" --header "${TEST_ROOT}/B.h"
        --source-root "${TEST_ROOT}" --module Probe
        --cache-dir "${TEST_ROOT}/cache"
        --out "${TEST_ROOT}/run${Run}/Probe.reflection.generated.cpp"
        --ts-dir "${TEST_ROOT}/run${Run}/ts" --timing
        -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
    if(NOT Err MATCHES "AgentHeaderTool: timing: headers=2 workers=[0-9]+ scan=[0-9.]+ms")
        message(FATAL_ERROR "Missing timing line:\n${Err}")
    endif()
    foreach(File IN ITEMS
        Probe.reflection.generated.cpp Probe.d.ts Probe.d.mts Probe.mjs Probe.ts.generated.cpp)
    if(File STREQUAL "Probe.reflection.generated.cpp")
        set(Path "${TEST_ROOT}/run${Run}/${File}")
    else()
        set(Path "${TEST_ROOT}/run${Run}/ts/${File}")
    endif()
        if(NOT EXISTS "${Path}")
            message(FATAL_ERROR "Missing generated file ${Path}")
        endif()
    endforeach()
endforeach()

foreach(File IN ITEMS
    Probe.reflection.generated.cpp ts/Probe.d.ts ts/Probe.d.mts ts/Probe.mjs ts/Probe.ts.generated.cpp)
    file(READ "${TEST_ROOT}/run1/${File}" First)
    file(READ "${TEST_ROOT}/run2/${File}" Second)
    if(NOT First STREQUAL Second)
        message(FATAL_ERROR "Parallel generation was not deterministic for ${File}")
    endif()
endforeach()

file(GLOB CacheFiles "${TEST_ROOT}/cache/*.json")
list(LENGTH CacheFiles CacheCount)
if(CacheCount LESS 2)
    message(FATAL_ERROR "Expected cached scan results for both headers, got ${CacheCount}")
endif()

# __has_include 探测到的缺失头出现后，热缓存必须失效并重新扫描。
file(WRITE "${TEST_ROOT}/Probe.h"
    "#include <AgentEngine/Reflection/Annotations.h>\n"
    "#if __has_include(\"Optional.h\")\n"
    "#include \"Optional.h\"\n"
    "#else\n"
    "using Result = int;\n"
    "#endif\n"
    "AGENT_FUNCTION(TSExport) Result ReadValue();\n")
run_scan(0 Out Err
    "${DOTNET}" "${TOOL}" --header "${TEST_ROOT}/Probe.h" --source-root "${TEST_ROOT}"
    --module CacheProbe --cache-dir "${TEST_ROOT}/probe-cache"
    --out "${TEST_ROOT}/probe-before/CacheProbe.reflection.generated.cpp"
    --ts-dir "${TEST_ROOT}/probe-before/ts" -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
file(READ "${TEST_ROOT}/probe-before/ts/CacheProbe.d.mts" ProbeBefore)
file(WRITE "${TEST_ROOT}/Optional.h" "using Result = bool;\n")
run_scan(0 Out Err
    "${DOTNET}" "${TOOL}" --header "${TEST_ROOT}/Probe.h" --source-root "${TEST_ROOT}"
    --module CacheProbe --cache-dir "${TEST_ROOT}/probe-cache"
    --out "${TEST_ROOT}/probe-after/CacheProbe.reflection.generated.cpp"
    --ts-dir "${TEST_ROOT}/probe-after/ts" -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
file(READ "${TEST_ROOT}/probe-after/ts/CacheProbe.d.mts" ProbeAfter)
if(ProbeBefore STREQUAL ProbeAfter OR NOT ProbeAfter MATCHES "function ReadValue\\(\\): boolean")
    message(FATAL_ERROR "Cache did not invalidate after __has_include candidate appeared")
endif()

file(WRITE "${TEST_ROOT}/Multi.h"
    "#include <AgentEngine/Reflection/Annotations.h>\n"
    "AGENT_FUNCTION(TSExport, TSName=\"not-valid\") int BadName();\n"
    "AGENT_FUNCTION(TSExport, TSReadOnly) int BadOption();\n"
    "AGENT_FUNCTION(TSExport, TSName=\"same\") int First();\n"
    "AGENT_FUNCTION(TSExport, TSName=\"same\") int Second();\n")
run_scan(1 Out Err
    "${DOTNET}" "${TOOL}" --header "${TEST_ROOT}/Multi.h" --module Probe
    -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
string(REGEX MATCHALL "error \\[AHT[0-9][0-9][0-9][0-9]\\]" Errors "${Err}")
list(LENGTH Errors ErrorCount)
if(ErrorCount LESS 3)
    message(FATAL_ERROR "Expected at least 3 diagnostics, got ${ErrorCount}:\n${Err}")
endif()
if(NOT Err MATCHES "Multi.h:2:[0-9]+: error \\[AHT[0-9]+\\]:")
    message(FATAL_ERROR "Diagnostic does not use file:line:col format:\n${Err}")
endif()

file(WRITE "${TEST_ROOT}/Invalid.h"
    "#include <AgentEngine/Reflection/Annotations.h>\n"
    "#include <variant>\n"
    "AGENT_INTERFACE(TSExport) class BadInterface {\n"
    "public:\n"
    "    virtual ~BadInterface() = default;\n"
    "    int Data = 0;\n"
    "    AGENT_FUNCTION(TSExport) virtual int Run() = 0;\n"
    "};\n"
    "AGENT_FUNCTION(TSExport) std::variant<int, double> BadVariant(std::variant<int, double> Input);\n")
run_scan(1 Out Err
    "${DOTNET}" "${TOOL}" --header "${TEST_ROOT}/Invalid.h" --module Probe
    -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
if(NOT Err MATCHES "AHT3019")
    message(FATAL_ERROR "Missing AGENT_INTERFACE diagnostic:\n${Err}")
endif()
if(NOT Err MATCHES "AHT3017")
    message(FATAL_ERROR "Missing ambiguous variant diagnostic:\n${Err}")
endif()

run_scan(0 Out Err
    "${DOTNET}" "${TOOL}" --header "${TEST_ROOT}/A.h" --header "${TEST_ROOT}/B.h" --timing
    -- "-resource-dir=${RESOURCE}" "-I${INCLUDE}")
if(NOT Out MATCHES "^\\[")
    message(FATAL_ERROR "Scan-only stdout is not JSON:\n${Out}")
endif()
if(NOT Err MATCHES "AgentHeaderTool: timing: headers=2")
    message(FATAL_ERROR "Scan-only run did not report timing:\n${Err}")
endif()

message(STATUS "Generator scenarios passed")
