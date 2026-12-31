using System.Text;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>生成 BODY_HEADERS 对应的 .generated.h；只负责友元和 Super 别名。</summary>
    internal static class CppBodyEmitter
    {
        public static string Emit(string Identifier, IReadOnlyList<FReflectedType> Types)
        {
            var Result = new StringBuilder("#pragma once\n#undef AGENT_CURRENT_FILE\n");
            Result.AppendLine($"#define AGENT_CURRENT_FILE {Identifier}");
            foreach (var NativeType in Types.Where(Entry => Entry.BodyLine != 0))
            {
                string Alias = NativeType.Bases.Length == 0 ? "" : $"using Super = ::{NativeType.Bases[0]};";
                string Friend = $"friend struct ::AgentEngine::Detail::TypeAccess<::{NativeType.Name}>;";
                Result.AppendLine($"#define {Identifier}_{NativeType.BodyLine} {Friend} {Alias}".TrimEnd());
            }
            return Result.ToString();
        }
    }
}
