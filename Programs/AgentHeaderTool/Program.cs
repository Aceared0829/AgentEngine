using System.Collections.Immutable;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using AgentEngine.ReflectionCodeGen;
using ClangSharp.Interop;

namespace AgentEngine.HeaderTool
{
    /// <summary>解析构建参数，调用生成流水线，并把诊断和产物交给发布层。</summary>
    internal static class Program
    {
        private static int Fail(string Message, string Code = DiagnosticCodes.InvalidArgument)
        {
            Console.Error.WriteLine($"AgentHeaderTool: error [{Code}]: {Message}");
            return 1;
        }

        private static int Main(string[] Args)
        {
            // 虚拟文件的原生缓冲区由调用方持有，所有入口头完成解析后统一释放。
            using var Overlay = new VirtualHeaders();
            var Headers = new List<HeaderInput>();
            var BodySources = new HashSet<string>(StringComparer.Ordinal);
            var BodyTargets = new HashSet<string>(StringComparer.Ordinal);
            var ImportMetaPaths = new List<string>();
            var ImportSpecifiers = new Dictionary<string, string>(StringComparer.Ordinal);
            string? Output = null, Module = null, SourceRoot = null, TypeScriptDirectory = null, CacheDirectory = null;
            bool Timing = false;
            var Flags = new List<string> { "-xc++", "-std=c++23", "-Wno-pragma-once-outside-header" };
            for (int Index = 0; Index < Args.Length; ++Index)
            {
                int RequiredCount = Args[Index] switch
                {
                    "--body" => 2,
                    "--source-root" or "--header" or "--module" or "--out" or "--ts-dir" or "--virtual-header" or "--cache-dir" or "--import-meta" or "--ts-import" => 1,
                    _ => 0
                };
                if (Args.Length - Index <= RequiredCount)
                {
                    return Fail($"Missing value for {Args[Index]}");
                }

                switch (Args[Index])
                {
                    case "--source-root":
                        SourceRoot = Path.GetFullPath(Args[++Index]);
                        break;
                    case "--header":
                        Headers.Add(new HeaderInput(Path.GetFullPath(Args[++Index]), null));
                        break;
                    case "--module":
                        Module = Args[++Index];
                        break;
                    case "--out":
                        Output = Args[++Index];
                        break;
                    case "--ts-dir":
                        TypeScriptDirectory = Path.GetFullPath(Args[++Index]);
                        break;
                    case "--cache-dir":
                        CacheDirectory = Path.GetFullPath(Args[++Index]);
                        break;
                    case "--import-meta":
                        ImportMetaPaths.Add(Path.GetFullPath(Args[++Index]));
                        break;
                    case "--ts-import":
                        string Mapping = Args[++Index];
                        int Equals = Mapping.IndexOf('=');
                        if (Equals <= 0 || Equals == Mapping.Length - 1)
                            return Fail("Expected --ts-import <Module>=<Specifier>");
                        string ImportModule = Mapping[..Equals];
                        if (!Regex.IsMatch(ImportModule, @"^[a-zA-Z_]\w*$"))
                            return Fail($"Invalid --ts-import module name: {ImportModule}");
                        if (!ImportSpecifiers.TryAdd(ImportModule, Mapping[(Equals + 1)..]))
                            return Fail($"Duplicate --ts-import for module {ImportModule}");
                        break;
                    case "--timing":
                        Timing = true;
                        break;
                    // 首次和增量扫描都覆盖本目标的生成头，避免旧行号宏污染新声明。
                    case "--body":
                        string Source = Path.GetFullPath(Args[++Index]);
                        string FilePath = Path.GetFullPath(Args[++Index]);
                        if (!BodyTargets.Add(FilePath) || !BodySources.Add(Source))
                        {
                            return Fail($"Duplicate body {FilePath}", DiagnosticCodes.DuplicateBodyHeader);
                        }
                        Headers.Add(new HeaderInput(Source, FilePath));
                        Overlay.Add(FilePath,
                            "#pragma once\n#undef AGENT_GENERATED_BODY\n#define AGENT_GENERATED_BODY()\n");
                        break;
                    case "--virtual-header":
                        Overlay.Add(Path.GetFullPath(Args[++Index]),
                            "#pragma once\n#define AGENT_GENERATED_BODY()\n");
                        break;
                    case "--":
                        Flags.AddRange(Args[(Index + 1)..]);
                        Index = Args.Length;
                        break;
                    default:
                        return Fail($"Unknown argument: {Args[Index]}");
                }
            }
            if (Headers.Count == 0)
            {
                return Fail("Specify at least one --header");
            }
            var MissingDiagnostics = new DiagnosticBag();
            var ExistingHeaders = new List<HeaderInput>();
            foreach (var Header in Headers)
            {
                if (!File.Exists(Header.Header))
                {
                    MissingDiagnostics.Error(DiagnosticCodes.MissingHeader,
                        SourceLocation.FromOrigin(Header.Header),
                        $"Missing header: {Header.Header}");
                }
                else
                {
                    ExistingHeaders.Add(Header);
                }
            }
            if (Output == null && TypeScriptDirectory != null)
            {
                return Fail("--ts-dir requires --out and --module");
            }
            if (Output != null && (Module == null || !Regex.IsMatch(Module, @"^[a-zA-Z_]\w*$")))
            {
                return Fail("Expected --module with a C++ identifier");
            }
            if (Output != null && Overlay.Count != Headers.Count(Header => Header.Body != null))
            {
                return Fail("Virtual headers are for scan-only probes");
            }

            if (ExistingHeaders.Count == 0 && MissingDiagnostics.HasErrors)
            {
                foreach (var Diagnostic in MissingDiagnostics.Sorted())
                    Console.Error.WriteLine(Diagnostic.Format());
                return 1;
            }

            string Root = SourceRoot ?? Environment.CurrentDirectory;
            FExternalMetadata? External = null;
            if (ImportMetaPaths.Count > 0)
            {
                try
                {
                    External = FExternalMetadata.Load(ImportMetaPaths, ImportSpecifiers);
                }
                catch (Exception Exception)
                {
                    return Fail($"Failed to load reflection metadata: {Exception.Message}");
                }
            }
            var MetadataFingerprint = string.Join("\u001f", ImportMetaPaths.Select(Path =>
                Path + ":" + Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(Path))))) +
                "\u001f" + string.Join("\u001f", ImportSpecifiers.OrderBy(Pair => Pair.Key, StringComparer.Ordinal)
                    .Select(Pair => Pair.Key + "=" + Pair.Value));
            var CompilerFingerprint = string.Join("\u001f", Flags) + "\u001f" + MetadataFingerprint;
            var Scanner = new CppHeaderScannerAdapter(Flags.ToArray(), Overlay.ToArray(), External);
            var Pipeline = new GenerationPipeline(Scanner);
            var Result = Pipeline.Run(new GenerationRequest(Module, Root, ExistingHeaders,
                MissingDiagnostics.HasErrors ? null : Output,
                MissingDiagnostics.HasErrors ? null : TypeScriptDirectory,
                CacheDirectory, CompilerFingerprint, Overlay.Fingerprint, External));

            var AllDiagnostics = new DiagnosticBag();
            AllDiagnostics.AddRange(MissingDiagnostics.Items);
            AllDiagnostics.AddRange(Result.Diagnostics);
            foreach (var Diagnostic in AllDiagnostics.Sorted())
            {
                Console.Error.WriteLine(Diagnostic.Format());
            }
            if (AllDiagnostics.HasErrors)
            {
                return 1;
            }

            if (Output == null)
            {
                // scan-only stdout 使用专用 DTO 裁剪内部发射字段，模型本身不再依赖 [JsonIgnore]。
                var Commands = Result.Commands.Select(Command => new CommandJson(
                    Command.Category, Command.Name, Command.Function, Command.Description, Command.Parameters,
                    Command.Origin, Command.bReturnsVoid, Command.Objects)).ToArray();
                Console.WriteLine(JsonSerializer.Serialize(Commands));
                PrintTiming(Result.Timing, TimeSpan.Zero, Timing);
                return 0;
            }

            var PublishWatch = Stopwatch.StartNew();
            OutputPublisher.Publish(Path.GetFullPath(Output), Result.Outputs, Result.GeneratedHeaders, Result.StampPath);
            PublishWatch.Stop();
            PrintTiming(Result.Timing, PublishWatch.Elapsed, Timing);
            return 0;
        }

        private static void PrintTiming(TimingReport Timing, TimeSpan Publish, bool Enabled)
        {
            if (!Enabled)
                return;
            Console.Error.WriteLine($"AgentHeaderTool: timing: headers={Timing.Headers} workers={Timing.Workers} " +
                $"scan={Milliseconds(Timing.Scan)} merge={Milliseconds(Timing.Merge)} " +
                $"validate={Milliseconds(Timing.Validate)} emit={Milliseconds(Timing.Emit)} " +
                $"publish={Milliseconds(Publish)} total={Milliseconds(Timing.Total + Publish)}");
            foreach (var Header in Timing.HeaderTimes)
            {
                Console.Error.WriteLine($"AgentHeaderTool: timing: header {Header.Index} {Header.Header} " +
                    Milliseconds(Header.Elapsed));
            }
        }

        private static string Milliseconds(TimeSpan Value) =>
            Value.TotalMilliseconds.ToString("0.##", CultureInfo.InvariantCulture) + "ms";
    }

    /// <summary>scan-only stdout 的 CLI 命令投影，不携带仅供发射使用的内部字段。</summary>
    internal sealed record CommandJson(
        string Category,
        string Name,
        string Function,
        string Description,
        ImmutableArray<string> Parameters,
        string Origin,
        bool ReturnsVoid,
        ImmutableArray<string?> Objects);

    /// <summary>托管虚拟头文件的原生内存，提前返回诊断时也能释放。</summary>
    internal sealed class VirtualHeaders : List<CXUnsavedFile>, IDisposable
    {
        private readonly List<(string Path, string Contents)> Entries = [];

        public void Add(string Path, string Contents)
        {
            Entries.Add((Path, Contents));
            Add(CXUnsavedFile.Create(Path, Contents));
        }

        /// <summary>虚拟头路径与内容指纹，用于让扫描缓存感知 Overlay 变化。</summary>
        public string Fingerprint
        {
            get
            {
                if (Entries.Count == 0)
                    return "";
                using var Hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                foreach (var (Path, Contents) in Entries
                             .OrderBy(Entry => Entry.Path, StringComparer.Ordinal)
                             .ThenBy(Entry => Entry.Contents, StringComparer.Ordinal))
                {
                    Hash.AppendData(Encoding.UTF8.GetBytes(Path));
                    Hash.AppendData([0]);
                    Hash.AppendData(Encoding.UTF8.GetBytes(Contents));
                    Hash.AppendData([0]);
                }
                return Convert.ToHexString(Hash.GetHashAndReset());
            }
        }

        public void Dispose()
        {
            foreach (var IncludedFile in this)
            {
                IncludedFile.Dispose();
            }
        }
    }
}
