using ClangSharp.Interop;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using AgentEngine.ReflectionCodeGen;

namespace AgentEngine.HeaderTool
{
    /// <summary>解析构建参数，协调反射扫描，并在校验成功后发布生成产物。</summary>
    internal static class Program
    {
        private static int Fail(string Message)
        {
            Console.Error.WriteLine($"AgentHeaderTool: {Message}");
            return 1;
        }

        // 仅在内容变化时原子替换单个文件，避免只改源码注释引发下游重新编译。
        private static void Publish(string FilePath, string Contents)
        {
            if (File.Exists(FilePath) && File.ReadAllText(FilePath) == Contents)
            {
                return;
            }

            File.WriteAllText(FilePath + ".tmp", Contents);
            File.Move(FilePath + ".tmp", FilePath, true);
        }

        private static string DepPath(string FilePath) => Path.GetFullPath(FilePath).Replace('\\', '/')
            .Replace("$", "$$").Replace(" ", "\\ ").Replace("#", "\\#");

        private static int Main(string[] Args)
        {
            // 虚拟文件的原生缓冲区由调用方持有，所有入口头完成解析后统一释放。
            using var Overlay = new VirtualHeaders();
            var Headers = new List<string>();
            var Bodies = new Dictionary<string, string>();
            string? Output = null, Module = null, SourceRoot = null, TypeScriptDirectory = null;
            var Flags = new List<string> { "-xc++", "-std=c++23", "-Wno-pragma-once-outside-header" };
            for (int Index = 0; Index < Args.Length; ++Index)
            {
                int RequiredCount = Args[Index] switch
                {
                    "--body" => 2,
                    "--source-root" or "--header" or "--module" or "--out" or "--ts-dir" or "--virtual-header" => 1,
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
                        Headers.Add(Path.GetFullPath(Args[++Index]));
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
                    // 首次和增量扫描都覆盖本目标的生成头，避免旧行号宏污染新声明。
                    case "--body":
                        string Source = Path.GetFullPath(Args[++Index]);
                        string FilePath = Path.GetFullPath(Args[++Index]);
                        Headers.Add(Source);
                        if (Bodies.ContainsValue(FilePath) || !Bodies.TryAdd(Source, FilePath))
                        {
                            return Fail($"Duplicate body {FilePath}");
                        }

                        Overlay.Add(CXUnsavedFile.Create(FilePath,
                            "#pragma once\n#undef AGENT_GENERATED_BODY\n#define AGENT_GENERATED_BODY()\n"));
                        break;
                    case "--virtual-header":
                        Overlay.Add(CXUnsavedFile.Create(Path.GetFullPath(Args[++Index]),
                            "#pragma once\n#define AGENT_GENERATED_BODY()\n"));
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

            var Dependencies = new HashSet<string>(Headers);
            var Commands = new List<FCommand>();
            var Types = new List<FReflectedType>();
            var TypeScriptTypes = new List<FSTSType>();
            var TypeScriptFunctions = new List<FSTSFunction>();
            var TypeScriptStaticValues = new List<FSTSStaticValue>();
            var Generated = new Dictionary<string, string>();
            foreach (var Header in Headers)
            {
                Bodies.TryGetValue(Header, out var Body);
                var LocalTypes = new List<FReflectedType>();
                if (!File.Exists(Header))
                {
                    return Fail($"Missing header: {Header}");
                }

                var Scanned = Scanner.Scan(Header, Flags.ToArray(), Overlay.ToArray(), Dependencies, LocalTypes, Body,
                    out var LocalTypeScriptTypes, out var LocalTypeScriptFunctions, out var LocalTypeScriptStaticValues);
                if (Scanned == null)
                {
                    return 1;
                }

                Commands.AddRange(Scanned);
                Types.AddRange(LocalTypes);
                TypeScriptTypes.AddRange(LocalTypeScriptTypes);
                TypeScriptFunctions.AddRange(LocalTypeScriptFunctions);
                TypeScriptStaticValues.AddRange(LocalTypeScriptStaticValues);
                if (Body != null)
                {
                    string FileId = "AGENT_FILE_" + Convert.ToHexString(
                        System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(Module + "/" + Path.GetRelativePath(SourceRoot ?? Environment.CurrentDirectory, Header))))[..16];
                    if (!Generated.TryAdd(Body, Generator.GenerateBody(FileId, LocalTypes)))
                    {
                        return Fail($"Repeated body header: {Header}");
                    }
                }
            }
            // 当前目标的虚拟头属于输出，不能再次写入自己的 depfile。
            Dependencies.ExceptWith(Bodies.Values);
            foreach (var Group in Commands.GroupBy(Candidate => (Candidate.Category, Candidate.Name)))
            {
                if (Group.Count() > 1)
                {
                    return Fail($"duplicate command {Group.Key}: " +
                        string.Join(", ", Group.Select(Candidate => Candidate.Origin)));
                }
            }

            var TypeScriptModule = new FSTypeScriptModule(TypeScriptTypes, TypeScriptFunctions, TypeScriptStaticValues);
            if (!Scanner.ValidateTypeScriptModule(TypeScriptModule))
            {
                return 1;
            }

            if (Output == null)
            {
                if (TypeScriptDirectory != null)
                    return Fail("--ts-dir requires --out and --module");
                Console.WriteLine(JsonSerializer.Serialize(Commands));
            }
            else
            {
                if (Module == null || !Regex.IsMatch(Module, @"^[a-zA-Z_]\w*$"))
                {
                    return Fail("Expected --module with a C++ identifier");
                }

                if (Overlay.Count != Bodies.Count)
                {
                    return Fail("Virtual headers are for scan-only probes");
                }

                var Includes = Headers.Select(Header => Path.GetRelativePath(SourceRoot ?? Environment.CurrentDirectory, Header)).ToList();
                var CppSource = Generator.Generate(Module, Includes, Commands, Types,
                    TypeScriptTypes.Select(Type => Type.NativeName));
                if (CppSource == null)
                {
                    return 1;
                }

                var TypeScriptOutputs = TypeScriptDirectory == null ? new Dictionary<string, string>() :
                    TypeScriptGenerator.Generate(Module, TypeScriptModule, Includes);
                if (TypeScriptOutputs == null)
                {
                    return 1;
                }

                foreach (var (FilePath, Contents) in Generated)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
                    Publish(FilePath, Contents);
                }
                Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(Output))!);
                Publish(Output + ".d", DepPath(Output + ".stamp") + ": " +
                    string.Join(" ", Dependencies.Select(DepPath).Order(StringComparer.Ordinal)) + "\n");
                foreach (var (FilePath, Contents) in TypeScriptOutputs)
                {
                    string FullPath = Path.Combine(TypeScriptDirectory!, FilePath);
                    Directory.CreateDirectory(Path.GetDirectoryName(FullPath)!);
                    Publish(FullPath, Contents);
                }
                Publish(Output, CppSource);
                // 仅回收本目标上次生成清单中的头，限制在当前配置的 include 根目录内。
                string Manifest = Output + ".headers";
                string Root = Path.GetFullPath(Path.Combine(Path.GetDirectoryName(Output)!, "../include")) + Path.DirectorySeparatorChar;
                if (File.Exists(Manifest))
                {
                    foreach (string Old in File.ReadLines(Manifest).Except(Generated.Keys))
                    {
                        if (Path.GetFullPath(Old).StartsWith(Root, StringComparison.Ordinal) &&
                            Old.EndsWith(".generated.h", StringComparison.Ordinal))
                        {
                            File.Delete(Old);
                        }
                    }
                }
                Publish(Manifest, string.Join("\n", Generated.Keys));
                File.WriteAllText(Output + ".stamp", "");
            }
            return 0;
        }
    }

    /// <summary>托管虚拟头文件的原生内存，提前返回诊断时也能释放。</summary>
    internal sealed class VirtualHeaders : List<CXUnsavedFile>, IDisposable
    {
        public void Dispose()
        {
            foreach (var IncludedFile in this)
            {
                IncludedFile.Dispose();
            }
        }
    }
}
