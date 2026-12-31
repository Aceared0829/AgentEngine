using System.Collections.Immutable;
namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>一个宏调用的校验结果；CLI 选项原样留给既有 CLI 扫描路径。</summary>
    internal sealed record FAnnotationOptions(
        bool TSExport,
        bool TSReadOnly,
        bool TSReadWrite,
        bool TSLegacyReadOnly,
        bool TSSubclassable,
        bool TSOverride,
        string? TSName,
        bool CLIImport,
        ImmutableArray<string> CliOptions,
        bool TSEvent = false,
        bool TSAsync = false,
        bool TSThreadSafe = false)
    {
        internal bool HasTypeScript => TSExport || TSReadOnly || TSReadWrite ||
            TSLegacyReadOnly || TSSubclassable || TSOverride || TSName != null || TSEvent ||
            TSAsync || TSThreadSafe;
    }

}
