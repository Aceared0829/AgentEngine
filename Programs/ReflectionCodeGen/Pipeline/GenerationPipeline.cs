using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using ClangSharp.Interop;

namespace AgentEngine.ReflectionCodeGen
{
    internal sealed record HeaderInput(string Header, string? Body);

    internal sealed record HeaderScanRequest(string Header, string? Body);

    internal sealed record HeaderScanResult(
        string Header,
        IReadOnlyList<FCommand> Commands,
        IReadOnlyList<FReflectedType> Types,
        IReadOnlyList<FSTSType> TypeScriptTypes,
        IReadOnlyList<FSTSFunction> TypeScriptFunctions,
        IReadOnlyList<FSTSStaticValue> TypeScriptStaticValues,
        IReadOnlyList<FDelegateModel> TypeScriptDelegates,
        IReadOnlyList<string> Dependencies,
        IReadOnlyList<Diagnostic> Diagnostics);

    internal interface IHeaderScanner
    {
        HeaderScanResult Scan(HeaderScanRequest Request);
    }

    /// <summary>把 libclang 扫描器适配到生成流水线；每次扫描使用独立诊断包和依赖集合。</summary>
    internal sealed class CppHeaderScannerAdapter : IHeaderScanner
    {
        private readonly string[] Flags;
        private readonly CXUnsavedFile[] Overlay;

        public CppHeaderScannerAdapter(string[] Flags, CXUnsavedFile[] Overlay)
        {
            this.Flags = Flags;
            this.Overlay = Overlay;
        }

        public HeaderScanResult Scan(HeaderScanRequest Request)
        {
            var Diagnostics = new DiagnosticBag();
            var Dependencies = new HashSet<string>(StringComparer.Ordinal);
            var Types = new List<FReflectedType>();
            var Commands = CppHeaderScanner.Scan(Request.Header, Flags, Overlay, Diagnostics, Dependencies, Types,
                Request.Body, out var TypeScriptTypes, out var TypeScriptFunctions, out var TypeScriptStaticValues,
                out var TypeScriptDelegates);
            return new HeaderScanResult(Request.Header, Commands ?? [], Types, TypeScriptTypes, TypeScriptFunctions,
                TypeScriptStaticValues, TypeScriptDelegates,
                Dependencies.OrderBy(Item => Item, StringComparer.Ordinal).ToArray(), Diagnostics.Items);
        }
    }

    internal sealed record GenerationRequest(
        string? Module,
        string SourceRoot,
        IReadOnlyList<HeaderInput> Headers,
        string? Output,
        string? TypeScriptDirectory);

    internal sealed record HeaderTiming(int Index, string Header, TimeSpan Elapsed);

    internal sealed record TimingReport(
        int Headers,
        int Workers,
        TimeSpan Scan,
        TimeSpan Merge,
        TimeSpan Validate,
        TimeSpan Emit,
        TimeSpan Total,
        IReadOnlyList<HeaderTiming> HeaderTimes);

    internal sealed record GenerationResult(
        IReadOnlyList<FCommand> Commands,
        IReadOnlyList<FReflectedType> Types,
        FSTypeScriptModule TypeScript,
        IReadOnlyDictionary<string, string> Outputs,
        IReadOnlyList<string> Dependencies,
        IReadOnlyList<string> GeneratedHeaders,
        IReadOnlyList<Diagnostic> Diagnostics,
        TimingReport Timing,
        string? StampPath);

    /// <summary>
    /// 生成流水线：并行扫描（每头独立 CXIndex）→ 按输入序归并 → 纯内存校验 → 发射。
    /// 输出路径和依赖在这里汇总，发布由 AgentHeaderTool 负责。
    /// </summary>
    internal sealed class GenerationPipeline
    {
        private readonly IHeaderScanner Scanner;

        public GenerationPipeline(IHeaderScanner Scanner)
        {
            this.Scanner = Scanner;
        }

        public GenerationResult Run(GenerationRequest Request)
        {
            var Total = Stopwatch.StartNew();
            var Results = new HeaderScanResult[Request.Headers.Count];
            var HeaderTimes = new HeaderTiming[Request.Headers.Count];
            int Workers = Math.Min(Math.Max(1, Environment.ProcessorCount), Math.Max(1, Request.Headers.Count));

            var Scan = Stopwatch.StartNew();
            Parallel.For(0, Request.Headers.Count, new ParallelOptions
            {
                MaxDegreeOfParallelism = Math.Max(1, Environment.ProcessorCount)
            }, Index =>
            {
                var Local = Stopwatch.StartNew();
                Results[Index] = Scanner.Scan(new HeaderScanRequest(Request.Headers[Index].Header,
                    Request.Headers[Index].Body));
                Local.Stop();
                HeaderTimes[Index] = new HeaderTiming(Index, Request.Headers[Index].Header, Local.Elapsed);
            });
            Scan.Stop();

            var Merge = Stopwatch.StartNew();
            var Diagnostics = new DiagnosticBag();
            var Commands = new List<FCommand>();
            var Types = new List<FReflectedType>();
            var TypeScriptTypes = new List<FSTSType>();
            var TypeScriptFunctions = new List<FSTSFunction>();
            var TypeScriptStaticValues = new List<FSTSStaticValue>();
            var TypeScriptDelegates = new List<FDelegateModel>();
            var Dependencies = new HashSet<string>(StringComparer.Ordinal);
            var GeneratedHeaders = new List<string>();
            var Outputs = new Dictionary<string, string>(StringComparer.Ordinal);

            for (int Index = 0; Index < Results.Length; ++Index)
            {
                var Result = Results[Index];
                Diagnostics.AddRange(Result.Diagnostics);
                Commands.AddRange(Result.Commands);
                Types.AddRange(Result.Types);
                TypeScriptTypes.AddRange(Result.TypeScriptTypes);
                TypeScriptFunctions.AddRange(Result.TypeScriptFunctions);
                TypeScriptStaticValues.AddRange(Result.TypeScriptStaticValues);
                TypeScriptDelegates.AddRange(Result.TypeScriptDelegates);
                Dependencies.Add(Result.Header);
                foreach (string Dependency in Result.Dependencies)
                    Dependencies.Add(Dependency);
                var Input = Request.Headers[Index];
                if (Input.Body != null)
                {
                    string Body = Path.GetFullPath(Input.Body);
                    GeneratedHeaders.Add(Body);
                    if (Request.Module != null)
                    {
                        string Relative = Path.GetRelativePath(Request.SourceRoot, Input.Header);
                        string FileId = "AGENT_FILE_" + Convert.ToHexString(
                            SHA256.HashData(Encoding.UTF8.GetBytes(Request.Module + "/" + Relative)))[..16];
                        Outputs[Body] = CppBodyEmitter.Emit(FileId, Result.Types);
                    }
                }
            }
            var TypeScript = new FSTypeScriptModule([.. TypeScriptTypes], [.. TypeScriptFunctions], [.. TypeScriptStaticValues])
            {
                Delegates = [.. TypeScriptDelegates]
            };
            Merge.Stop();

            var Validate = Stopwatch.StartNew();
            TypeScriptValidator.Validate(TypeScript, Diagnostics);
            ReflectionValidator.Validate(Types, Diagnostics);
            CliValidator.Validate(Commands, Diagnostics);
            Validate.Stop();

            var Emit = Stopwatch.StartNew();
            if (!Diagnostics.HasErrors && Request.Output != null)
            {
                if (string.IsNullOrEmpty(Request.Module))
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidArgument, null,
                        "Expected --module with a C++ identifier");
                }
                else
                {
                    var Includes = Request.Headers.Select(Input =>
                        Path.GetRelativePath(Request.SourceRoot, Input.Header)).ToList();
                    string? CppSource = CppReflectionEmitter.Emit(Request.Module, Includes, Commands, Types,
                        TypeScriptTypes.Select(Type => Type.NativeName));
                    if (CppSource == null)
                    {
                        Diagnostics.Error(DiagnosticCodes.InvalidSourceDeclaration, null,
                            "Reflection emission failed");
                    }
                    else
                    {
                        string Output = Path.GetFullPath(Request.Output);
                        Outputs[Output] = CppSource;
                        var SortedDependencies = Dependencies.Where(Dependency => !GeneratedHeaders.Contains(Dependency))
                            .OrderBy(Dependency => Dependency, StringComparer.Ordinal).ToArray();
                        Outputs[Output + ".d"] = DepPath(Output + ".stamp") + ": " +
                            string.Join(" ", SortedDependencies.Select(DepPath)) + "\n";
                        Outputs[Output + ".headers"] = string.Join("\n", GeneratedHeaders);
                    }

                    if (Request.TypeScriptDirectory != null && !Diagnostics.HasErrors)
                    {
                        var Resolved = TypeScriptModuleResolver.Resolve(TypeScript);
                        string? Adapter = TsAdapterEmitter.EmitAdapter(Request.Module, Resolved, Includes,
                            out var AccessorFunctions);
                        if (Adapter == null)
                        {
                            Diagnostics.Error(DiagnosticCodes.InvalidTypeScriptDeclaration, null,
                                "TypeScript adapter emission failed");
                        }
                        else
                        {
                            var Functions = Resolved.Functions.Concat(AccessorFunctions).ToList();
                            var Declaration = TsDeclarationEmitter.Emit(Resolved, Functions);
                            string Directory = Path.GetFullPath(Request.TypeScriptDirectory);
                            Outputs[Path.Combine(Directory, Request.Module + ".d.ts")] = Declaration.Declaration;
                            Outputs[Path.Combine(Directory, Request.Module + ".d.mts")] = Declaration.Declaration;
                            Outputs[Path.Combine(Directory, Request.Module + ".mjs")] =
                                TsBootstrapEmitter.Emit(Request.Module, Declaration.TopLevel);
                            Outputs[Path.Combine(Directory, Request.Module + ".ts.generated.cpp")] = Adapter;
                        }
                    }
                }
            }
            Emit.Stop();
            Total.Stop();

            return new GenerationResult(Commands, Types, TypeScript, Outputs, Dependencies.ToArray(), GeneratedHeaders,
                Diagnostics.Sorted(), new TimingReport(Request.Headers.Count, Workers, Scan.Elapsed, Merge.Elapsed,
                    Validate.Elapsed, Emit.Elapsed, Total.Elapsed, HeaderTimes),
                Request.Output == null ? null : Path.GetFullPath(Request.Output) + ".stamp");
        }

        private static string DepPath(string FilePath) => Path.GetFullPath(FilePath).Replace('\\', '/')
            .Replace("$", "$$").Replace(" ", "\\ ").Replace("#", "\\#");
    }
}
