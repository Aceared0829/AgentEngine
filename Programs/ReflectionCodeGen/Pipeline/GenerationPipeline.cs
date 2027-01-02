using System.Diagnostics;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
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
        IReadOnlyList<Diagnostic> Diagnostics,
        IReadOnlyList<string>? CacheProbes = null);

    internal interface IHeaderScanner
    {
        HeaderScanResult Scan(HeaderScanRequest Request);
    }

    /// <summary>把 libclang 扫描器适配到生成流水线；每次扫描使用独立诊断包和依赖集合。</summary>
    internal sealed class CppHeaderScannerAdapter : IHeaderScanner
    {
        private readonly string[] Flags;
        private readonly CXUnsavedFile[] Overlay;
        private readonly FExternalMetadata? External;

        public CppHeaderScannerAdapter(string[] Flags, CXUnsavedFile[] Overlay,
            FExternalMetadata? External = null)
        {
            this.Flags = Flags;
            this.Overlay = Overlay;
            this.External = External;
        }

        public HeaderScanResult Scan(HeaderScanRequest Request)
        {
            var Diagnostics = new DiagnosticBag();
            var Dependencies = new HashSet<string>(StringComparer.Ordinal);
            var CacheProbes = new HashSet<string>(StringComparer.Ordinal);
            var Types = new List<FReflectedType>();
            var Commands = CppHeaderScanner.Scan(Request.Header, Flags, Overlay, Diagnostics, Dependencies, Types,
                Request.Body, out var TypeScriptTypes, out var TypeScriptFunctions, out var TypeScriptStaticValues,
                out var TypeScriptDelegates, External, CacheProbes);
            return new HeaderScanResult(Request.Header, Commands ?? [], Types, TypeScriptTypes, TypeScriptFunctions,
                TypeScriptStaticValues, TypeScriptDelegates,
                Dependencies.OrderBy(Item => Item, StringComparer.Ordinal).ToArray(), Diagnostics.Items,
                CacheProbes.OrderBy(Item => Item, StringComparer.Ordinal).ToArray());
        }
    }

    internal sealed record GenerationRequest(
        string? Module,
        string SourceRoot,
        IReadOnlyList<HeaderInput> Headers,
        string? Output,
        string? TypeScriptDirectory,
        string? CacheDirectory = null,
        string? CompilerFingerprint = null,
        string? OverlayFingerprint = null,
        FExternalMetadata? External = null);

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
    /// 单头增量扫描缓存。缓存键由入口头、编译器参数、工具指纹与传递依赖内容哈希共同决定；
    /// 依赖列表来自上一次扫描结果，命中前逐个校验内容，失效则重新扫描并覆盖。
    /// </summary>
    internal sealed class HeaderScanCache
    {
        private sealed record CacheDependency(string Path, string Hash);
        private sealed record CacheEntry(
            int Version,
            string Header,
            string? Body,
            string CompilerFingerprint,
            string ToolFingerprint,
            string OverlayFingerprint,
            string HeaderHash,
            CacheDependency[] Dependencies,
            CacheDependency[] Probes,
            HeaderScanResult Result);

        private static readonly JsonSerializerOptions SerializerOptions = new()
        {
            WriteIndented = false,
        };

        private readonly string Directory;
        private readonly string CompilerFingerprint;
        private readonly string OverlayFingerprint;
        private readonly string ToolFingerprint;
        private readonly HashSet<string> GeneratedBodies;

        public HeaderScanCache(string CacheDirectory, string? CompilerFingerprint, string? OverlayFingerprint = null,
            IEnumerable<string>? GeneratedBodies = null)
        {
            Directory = Path.GetFullPath(CacheDirectory);
            this.CompilerFingerprint = CompilerFingerprint ?? "";
            this.OverlayFingerprint = OverlayFingerprint ?? "";
            ToolFingerprint = ComputeToolFingerprint();
            this.GeneratedBodies = new HashSet<string>(
                (GeneratedBodies ?? []).Select(Path.GetFullPath), StringComparer.Ordinal);
            System.IO.Directory.CreateDirectory(Directory);
        }

        public HeaderScanResult Scan(IHeaderScanner Scanner, HeaderScanRequest Request)
        {
            string Header = Path.GetFullPath(Request.Header);
            string? Body = Request.Body == null ? null : Path.GetFullPath(Request.Body);
            string Key = CacheKey(Header, Body);
            string CachePath = Path.Combine(Directory, Key + ".json");
            HeaderScanResult? Cached = TryLoad(CachePath, Header, Body);
            if (Cached != null)
                return Cached;

            HeaderScanResult Result = Scanner.Scan(Request);
            TryStore(CachePath, Header, Body, Result);
            return Result;
        }

        private string CacheKey(string Header, string? Body)
        {
            string Base = string.Join("\u001f", "v4", Header, Body ?? "", CompilerFingerprint,
                ToolFingerprint, OverlayFingerprint);
            return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(Base)));
        }

        private static bool IsSamePath(string FilePath, string? Target)
        {
            if (Target == null)
                return false;
            try
            {
                return string.Equals(Path.GetFullPath(FilePath), Target, StringComparison.Ordinal);
            }
            catch (Exception)
            {
                return false;
            }
        }

        private bool IsGeneratedBody(string FilePath)
        {
            try
            {
                return GeneratedBodies.Contains(Path.GetFullPath(FilePath));
            }
            catch (Exception)
            {
                return false;
            }
        }

        private HeaderScanResult? TryLoad(string CachePath, string Header, string? Body)
        {
            if (!File.Exists(CachePath))
                return null;
            try
            {
                CacheEntry? Entry = JsonSerializer.Deserialize<CacheEntry>(
                    File.ReadAllText(CachePath), SerializerOptions);
                if (Entry == null || Entry.Version != 4 || Entry.Header != Header || Entry.Body != Body ||
                    Entry.CompilerFingerprint != CompilerFingerprint || Entry.ToolFingerprint != ToolFingerprint ||
                    Entry.OverlayFingerprint != OverlayFingerprint)
                    return null;
                string? HeaderHash = FileHash(Header);
                if (HeaderHash == null || HeaderHash != Entry.HeaderHash)
                    return null;
                foreach (CacheDependency Dependency in Entry.Dependencies)
                {
                    string? Hash = FileHash(Dependency.Path);
                    if (Hash == null || Hash != Dependency.Hash)
                        return null;
                }
                foreach (CacheDependency Probe in Entry.Probes ?? [])
                {
                    string Hash = FileHash(Probe.Path) ?? "";
                    if (Hash != Probe.Hash)
                        return null;
                }
                return Entry.Result;
            }
            catch (Exception)
            {
                return null;
            }
        }

        private void TryStore(string CachePath, string Header, string? Body, HeaderScanResult Result)
        {
            string? Temporary = null;
            try
            {
                if (Result.Diagnostics.Any(Diagnostic => Diagnostic.Severity == DiagnosticSeverity.Error))
                    return;
                string? HeaderHash = FileHash(Header);
                if (HeaderHash == null)
                    return;
                // --body 目标由 Overlay 提供虚拟内容，磁盘上的旧 .generated.h 不应参与依赖哈希。
                CacheDependency[] Dependencies = Result.Dependencies
                    .Where(Path => !IsSamePath(Path, Body) && !IsGeneratedBody(Path))
                    .Select(Path => new CacheDependency(Path, FileHash(Path) ?? ""))
                    .ToArray();
                CacheDependency[] Probes = (Result.CacheProbes ?? [])
                    .Where(Path => !IsSamePath(Path, Body) && !IsGeneratedBody(Path))
                    .Select(Path => new CacheDependency(Path, FileHash(Path) ?? ""))
                    .ToArray();
                CacheEntry Entry = new(4, Header, Body, CompilerFingerprint, ToolFingerprint, OverlayFingerprint,
                    HeaderHash, Dependencies, Probes, Result);
                string Text = JsonSerializer.Serialize(Entry, SerializerOptions);
                Temporary = CachePath + ".tmp-" + Guid.NewGuid().ToString("N");
                using (var Stream = new FileStream(Temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None,
                           4096, FileOptions.None))
                {
                    using var Writer = new StreamWriter(Stream, new UTF8Encoding(encoderShouldEmitUTF8Identifier: false),
                        1024, leaveOpen: true);
                    Writer.Write(Text);
                    Writer.Flush();
                    Stream.Flush(true);
                }
                File.Move(Temporary, CachePath, overwrite: true);
                Temporary = null;
            }
            catch (Exception)
            {
                // 缓存是加速手段，失败不能改变生成结果或诊断。
            }
            finally
            {
                if (Temporary != null)
                {
                    try
                    {
                        File.Delete(Temporary);
                    }
                    catch (Exception)
                    {
                        // 临时文件清理失败同样不能影响生成结果。
                    }
                }
            }
        }

        private static string? FileHash(string Path)
        {
            try
            {
                return Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(Path)));
            }
            catch (Exception)
            {
                return null;
            }
        }

        private static string ComputeToolFingerprint()
        {
            var Locations = new List<string>();
            string Library = typeof(GenerationPipeline).Assembly.Location;
            if (Library.Length > 0)
                Locations.Add(Library);
            string? Entry = Assembly.GetEntryAssembly()?.Location;
            if (!string.IsNullOrEmpty(Entry) && Entry != Library)
                Locations.Add(Entry);
            if (Locations.Count > 0 && Locations.All(File.Exists))
            {
                using var Hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                foreach (string Location in Locations)
                {
                    Hash.AppendData(Encoding.UTF8.GetBytes(Location));
                    Hash.AppendData(File.ReadAllBytes(Location));
                }
                return Convert.ToHexString(Hash.GetHashAndReset());
            }
            return typeof(GenerationPipeline).Assembly.FullName ?? "AgentEngine.ReflectionCodeGen";
        }
    }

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

            var GeneratedBodies = Request.Headers
                .Where(Input => Input.Body != null)
                .Select(Input => Input.Body!)
                .ToArray();
            var Cache = Request.CacheDirectory == null
                ? null
                : new HeaderScanCache(Request.CacheDirectory, Request.CompilerFingerprint, Request.OverlayFingerprint,
                    GeneratedBodies);
            var Scan = Stopwatch.StartNew();
            Parallel.For(0, Request.Headers.Count, new ParallelOptions
            {
                MaxDegreeOfParallelism = Math.Max(1, Environment.ProcessorCount)
            }, Index =>
            {
                var Local = Stopwatch.StartNew();
                var ScanRequest = new HeaderScanRequest(Request.Headers[Index].Header,
                    Request.Headers[Index].Body);
                Results[Index] = Cache == null ? Scanner.Scan(ScanRequest) : Cache.Scan(Scanner, ScanRequest);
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
            CliValidator.Validate(Commands, Diagnostics, Types, Request.External);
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
                    var Resolved = TypeScriptModuleResolver.Resolve(TypeScript);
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
                        string MetaPath = Path.Combine(Path.GetDirectoryName(Output)!,
                            Request.Module + ".reflection-meta.json");
                        Outputs[MetaPath] = ReflectionMetaEmitter.Emit(Request.Module, Resolved, Types);
                    }

                    if (Request.TypeScriptDirectory != null && !Diagnostics.HasErrors)
                    {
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
