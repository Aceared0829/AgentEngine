function(run_scan header expected)
    execute_process(COMMAND "${DOTNET}" "${TOOL}" --header "${header}" --module Probe
        --out "${TEST_ROOT}/Probe.cpp" --ts-dir "${TEST_ROOT}/ts" --
        "-resource-dir=${RESOURCE}" "-I${INCLUDE}"
        RESULT_VARIABLE Status OUTPUT_VARIABLE Out ERROR_VARIABLE Err)
    if(NOT Status EQUAL expected)
        message(FATAL_ERROR "${header}: expected ${expected}, got ${Status}\n${Out}\n${Err}")
    endif()
    set(ScanErrors "${Err}" PARENT_SCOPE)
endfunction()

file(MAKE_DIRECTORY "${TEST_ROOT}")
set(Valid "${TEST_ROOT}/Valid.h")
file(WRITE "${Valid}" "#include <AgentEngine/Reflection/Annotations.h>\nAGENT_FUNCTION(TSExport, TSName=\"renamed\") int Native(int Value);\n")
run_scan("${Valid}" 0)
foreach(name IN ITEMS Probe.d.ts Probe.d.mts Probe.mjs Probe.ts.generated.cpp)
    if(NOT EXISTS "${TEST_ROOT}/ts/${name}")
        message(FATAL_ERROR "Missing TypeScript output ${name}")
    endif()
endforeach()
file(READ "${TEST_ROOT}/ts/Probe.d.ts" Declaration)
if(NOT Declaration MATCHES "renamed")
    message(FATAL_ERROR "TSName was not applied to the declaration")
endif()

# 开启 TS 但删除全部导出时仍发布有效的空模块，避免旧适配源码残留并被编译。
set(Empty "${TEST_ROOT}/Empty.h")
file(WRITE "${Empty}" "#include <AgentEngine/Reflection/Annotations.h>\nAGENT_FUNCTION() int NativeOnly();\n")
run_scan("${Empty}" 0)
foreach(name IN ITEMS Probe.d.ts Probe.d.mts Probe.mjs Probe.ts.generated.cpp)
    if(NOT EXISTS "${TEST_ROOT}/ts/${name}")
        message(FATAL_ERROR "Empty TypeScript module did not publish ${name}")
    endif()
endforeach()
file(READ "${TEST_ROOT}/ts/Probe.d.ts" EmptyDeclaration)
if(EmptyDeclaration MATCHES "renamed")
    message(FATAL_ERROR "Removed TypeScript export survived regeneration")
endif()

set(Container "${TEST_ROOT}/Container.h")
file(WRITE "${Container}" "#include <AgentEngine/Reflection/Annotations.h>\n#include <vector>\n#include <optional>\nAGENT_FUNCTION(TSExport) std::vector<int> Values(std::vector<int> Input);\nAGENT_FUNCTION(TSExport) std::optional<int> Maybe(std::optional<int> Input);\n")
run_scan("${Container}" 0)
file(READ "${TEST_ROOT}/ts/Probe.d.ts" ContainerDeclaration)
if(NOT ContainerDeclaration MATCHES "number\\[\\]")
    message(FATAL_ERROR "Container declaration was not generated: ${ContainerDeclaration}")
endif()

set(NoexceptFalse "${TEST_ROOT}/NoexceptFalse.h")
file(WRITE "${NoexceptFalse}" "#include <AgentEngine/Reflection/Annotations.h>\nAGENT_CLASS(TSExport, TSSubclassable) class Good { public: AGENT_CONSTRUCTOR(TSExport) Good() = default; AGENT_FUNCTION(TSExport, TSOverride) virtual int Method() noexcept(false); };\n")
run_scan("${NoexceptFalse}" 0)

# 跨入口头的委托别名应能在合并后解析，且与入口头顺序无关。
set(DelegateAliasHeader "${TEST_ROOT}/DelegateAlias.h")
set(DelegateUserHeader "${TEST_ROOT}/DelegateUser.h")
file(WRITE "${DelegateAliasHeader}" "#include <AgentEngine/Reflection/Annotations.h>\n#include <AgentEngine/Reflection/Delegate.h>\nnamespace Cross { AGENT_DELEGATE(TSExport) using FCrossPing = AgentEngine::TMulticastDelegate<void(int)>; }\n")
file(WRITE "${DelegateUserHeader}" "#include <AgentEngine/Reflection/Annotations.h>\n#include \"${DelegateAliasHeader}\"\nnamespace Cross { AGENT_FUNCTION(TSExport) void UseCross(FCrossPing Handler, int Value); }\n")
execute_process(COMMAND "${DOTNET}" "${TOOL}"
    --header "${DelegateAliasHeader}" --header "${DelegateUserHeader}"
    --module ProbeCross --out "${TEST_ROOT}/ProbeCross.cpp" --ts-dir "${TEST_ROOT}/ts-cross" --
    "-resource-dir=${RESOURCE}" "-I${INCLUDE}"
    RESULT_VARIABLE CrossStatus OUTPUT_VARIABLE CrossOut ERROR_VARIABLE CrossErr)
if(NOT CrossStatus EQUAL 0)
    message(FATAL_ERROR "Cross-header delegate (alias first) failed: ${CrossOut}\n${CrossErr}")
endif()
execute_process(COMMAND "${DOTNET}" "${TOOL}"
    --header "${DelegateUserHeader}" --header "${DelegateAliasHeader}"
    --module ProbeCross --out "${TEST_ROOT}/ProbeCross.cpp" --ts-dir "${TEST_ROOT}/ts-cross" --
    "-resource-dir=${RESOURCE}" "-I${INCLUDE}"
    RESULT_VARIABLE CrossRevStatus OUTPUT_VARIABLE CrossRevOut ERROR_VARIABLE CrossRevErr)
if(NOT CrossRevStatus EQUAL 0)
    message(FATAL_ERROR "Cross-header delegate (user first) failed: ${CrossRevOut}\n${CrossRevErr}")
endif()

# 多个独立错误（缺失入口头、多个未知类型）应在单次扫描中全部报告。
execute_process(COMMAND "${DOTNET}" "${TOOL}"
    --header "${TEST_ROOT}/MissingOne.h" --header "${TEST_ROOT}/MissingTwo.h"
    --module ProbeMissing --out "${TEST_ROOT}/ProbeMissing.cpp" --ts-dir "${TEST_ROOT}/ts-missing" --
    "-resource-dir=${RESOURCE}" "-I${INCLUDE}"
    RESULT_VARIABLE MissingStatus OUTPUT_VARIABLE MissingOut ERROR_VARIABLE MissingErr)
if(NOT MissingStatus EQUAL 1)
    message(FATAL_ERROR "Missing headers should fail with 1, got ${MissingStatus}")
endif()
if(NOT MissingErr MATCHES "MissingOne\\.h" OR NOT MissingErr MATCHES "MissingTwo\\.h")
    message(FATAL_ERROR "Expected both missing headers to be reported, got:\n${MissingErr}")
endif()

set(TwoUnknown "${TEST_ROOT}/TwoUnknown.h")
file(WRITE "${TwoUnknown}" "#include <AgentEngine/Reflection/Annotations.h>\nUnknownAlpha First();\nUnknownBeta Second();\n")
run_scan("${TwoUnknown}" 1)
if(NOT ScanErrors MATCHES "UnknownAlpha" OR NOT ScanErrors MATCHES "UnknownBeta")
    message(FATAL_ERROR "Expected both unknown types to be reported, got:\n${ScanErrors}")
endif()

# 缺失入口头不应阻断同一次扫描中其余有效入口头的诊断收集。
execute_process(COMMAND "${DOTNET}" "${TOOL}"
    --header "${TEST_ROOT}/MissingMix.h" --header "${TwoUnknown}"
    --module ProbeMix --out "${TEST_ROOT}/ProbeMix.cpp" --ts-dir "${TEST_ROOT}/ts-mix" --
    "-resource-dir=${RESOURCE}" "-I${INCLUDE}"
    RESULT_VARIABLE MixStatus OUTPUT_VARIABLE MixOut ERROR_VARIABLE MixErr)
if(NOT MixStatus EQUAL 1)
    message(FATAL_ERROR "Mixed missing/invalid headers should fail with 1, got ${MixStatus}")
endif()
if(NOT MixErr MATCHES "MissingMix\\.h" OR NOT MixErr MATCHES "UnknownAlpha" OR NOT MixErr MATCHES "UnknownBeta")
    message(FATAL_ERROR "Expected missing header and both unknown types to be reported, got:\n${MixErr}")
endif()

# 同一头文件内的 Clang 解析错误不应掩盖独立的宏选项诊断。
set(ParseAndMacro "${TEST_ROOT}/ParseAndMacro.h")
file(WRITE "${ParseAndMacro}" "#include <AgentEngine/Reflection/Annotations.h>\nUnknownGamma Bad();\nAGENT_FUNCTION(TSExport, BadOption) void Good();\n")
run_scan("${ParseAndMacro}" 1)
if(NOT ScanErrors MATCHES "AHT1003" OR NOT ScanErrors MATCHES "UnknownGamma" OR
   NOT ScanErrors MATCHES "AHT1005" OR NOT ScanErrors MATCHES "BadOption")
    message(FATAL_ERROR "Expected both parse error and macro option diagnostic, got:\n${ScanErrors}")
endif()

set(ParseAndClass "${TEST_ROOT}/ParseAndClass.h")
file(WRITE "${ParseAndClass}" "#include <AgentEngine/Reflection/Annotations.h>\nUnknownDelta Broken();\nAGENT_CLASS()\nvoid NotAClass();\n")
run_scan("${ParseAndClass}" 1)
if(NOT ScanErrors MATCHES "AHT1003" OR NOT ScanErrors MATCHES "UnknownDelta" OR
   NOT ScanErrors MATCHES "AHT1009" OR NOT ScanErrors MATCHES "AGENT_CLASS")
    message(FATAL_ERROR "Expected both parse error and AGENT_CLASS diagnostic, got:\n${ScanErrors}")
endif()

set(Cases
    "Duplicate^AGENT_FUNCTION(TSExport, TSName=\"same\") int One()@SEMI@ AGENT_FUNCTION(TSExport, TSName=\"same\") int Two()@SEMI@^duplicate"
    "Access^AGENT_FUNCTION(TSExport, TSReadOnly, TSReadWrite) int Bad()@SEMI@^TSRead"
    "Name^AGENT_FUNCTION(TSExport, TSName=\"not-valid\") int Bad()@SEMI@^identifier|TSName"
    "UniquePtrParam^#include <memory>\nAGENT_FUNCTION(TSExport) int Bad(std::unique_ptr<int> Value)@SEMI@^unique_ptr|ownership|TypeScript"
    "ScalarPointer^AGENT_FUNCTION(TSExport) int Bad(int* Value)@SEMI@^unsupported|pointer|TypeScript"
    "Override^AGENT_FUNCTION(TSExport, TSOverride) int Bad()@SEMI@^only valid on member methods"
    "NoexceptOverride^AGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ AGENT_FUNCTION(TSExport, TSOverride) virtual int Method() noexcept@SEMI@ }@SEMI@^noexcept|non-throwing"
    "ThrowOverride^AGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ AGENT_FUNCTION(TSExport, TSOverride) virtual int Method() throw()@SEMI@ }@SEMI@^non-throwing|exception"
    "ExpectedOverride^#include <expected>\n#include <string>\nAGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ AGENT_FUNCTION(TSExport, TSOverride) virtual std::expected<int, std::string> Method()@SEMI@ }@SEMI@^expected"
    "FinalSubclass^AGENT_CLASS(TSExport, TSSubclassable) class Bad final { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ }@SEMI@^final class"
    "NonVirtualOverride^AGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ AGENT_FUNCTION(TSExport, TSOverride) int Method()@SEMI@ }@SEMI@^virtual method"
    "OverrideNoSubclassable^AGENT_CLASS(TSExport) class Bad { public: AGENT_FUNCTION(TSExport, TSOverride) virtual int Method()@SEMI@ }@SEMI@^TSSubclassable"
    "PureMissing^AGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_CONSTRUCTOR(TSExport) Bad() = default@SEMI@ AGENT_FUNCTION(TSExport) virtual int Method() = 0@SEMI@ }@SEMI@^pure virtual"
    "SubclassNoCtor^AGENT_CLASS(TSExport, TSSubclassable) class Bad { public: AGENT_FUNCTION(TSExport, TSOverride) virtual int Method()@SEMI@ }@SEMI@^requires an exported AGENT_CONSTRUCTOR")
foreach(case IN LISTS Cases)
    string(REPLACE "^" ";" fields "${case}")
    list(GET fields 0 name)
    list(GET fields 1 body)
    list(GET fields 2 pattern)
    string(REPLACE "@SEMI@" ";" body "${body}")
    set(Header "${TEST_ROOT}/${name}.h")
    file(WRITE "${Header}" "#include <AgentEngine/Reflection/Annotations.h>\n${body}\n")
    run_scan("${Header}" 1)
    if(NOT ScanErrors MATCHES "${pattern}")
        message(FATAL_ERROR "${name}: expected diagnostic ${pattern}, got ${ScanErrors}")
    endif()
endforeach()

message(STATUS "TypeScript scan scenarios passed")
