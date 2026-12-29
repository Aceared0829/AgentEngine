#pragma once
#include <AgentEngine/Reflection/Annotations.h>
#include <string>
#include "Scan.generated.h"
struct Probe { AGENT_GENERATED_BODY() };
#if ENABLE_TEXT
/** 测试扫描
 * 第二行
 * @param Value internal */
AGENT_FUNCTION(CLIImport, CLICategory="test", CLIName="echo")
std::string Echo(const std::string& Value);
#endif
