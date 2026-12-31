using AgentEngine.ReflectionCodeGen;

namespace AgentEngine.HeaderTool
{
    /// <summary>把生成结果原子发布到磁盘；内容不变时不重写，并清理上次清单中的旧生成头。</summary>
    internal static class OutputPublisher
    {
        public static void Publish(string Output, IReadOnlyDictionary<string, string> Outputs,
            IReadOnlyList<string> GeneratedHeaders, string? StampPath)
        {
            string Manifest = Output + ".headers";
            string[] OldHeaders = File.Exists(Manifest) ? File.ReadAllLines(Manifest) : [];

            foreach (var (FilePath, Contents) in Outputs)
            {
                if (FilePath == Manifest)
                    continue;
                PublishFile(FilePath, Contents);
            }

            string Root = Path.GetFullPath(Path.Combine(Path.GetDirectoryName(Output)!, "../include")) +
                          Path.DirectorySeparatorChar;
            foreach (string Old in OldHeaders.Except(GeneratedHeaders))
            {
                if (Path.GetFullPath(Old).StartsWith(Root, StringComparison.Ordinal) &&
                    Old.EndsWith(".generated.h", StringComparison.Ordinal))
                {
                    File.Delete(Old);
                }
            }

            if (Outputs.TryGetValue(Manifest, out string? ManifestContents))
                PublishFile(Manifest, ManifestContents);
            if (StampPath != null)
                File.WriteAllText(StampPath, "");
        }

        private static void PublishFile(string FilePath, string Contents)
        {
            if (File.Exists(FilePath) && File.ReadAllText(FilePath) == Contents)
                return;
            Directory.CreateDirectory(Path.GetDirectoryName(FilePath)!);
            File.WriteAllText(FilePath + ".tmp", Contents);
            File.Move(FilePath + ".tmp", FilePath, true);
        }
    }
}
