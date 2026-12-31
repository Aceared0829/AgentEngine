using System.Text.RegularExpressions;

namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>CLI 命令的纯内存校验器；负责命令冲突和生成期 flag 约束。</summary>
    internal static class CliValidator
    {
        public static void Validate(IReadOnlyList<FCommand> Commands, DiagnosticBag Diagnostics)
        {
            foreach (var Group in Commands.GroupBy(Command => (Command.Category, Command.Name)))
            {
                if (Group.Count() > 1)
                {
                    Diagnostics.Error(DiagnosticCodes.DuplicateCommand,
                        SourceLocation.FromOrigin(Group.First().Origin),
                        $"duplicate command ({Group.Key.Category}, {Group.Key.Name}): " +
                        string.Join(", ", Group.Select(Command => Command.Origin)));
                }
            }

            foreach (var Command in Commands)
            {
                var Flags = Command.Parameters.Select(MakeFlag).ToArray();
                if (Flags.Distinct(StringComparer.Ordinal).Count() != Flags.Length ||
                    Flags.Contains("--json", StringComparer.Ordinal))
                {
                    Diagnostics.Error(DiagnosticCodes.InvalidCliFlag,
                        SourceLocation.FromOrigin(Command.Origin),
                        "duplicate or reserved parameter flag");
                }
            }
        }

        private static string MakeFlag(string Name) =>
            "--" + Regex.Replace(Name, "([a-z0-9])([A-Z])", "$1-$2").ToLowerInvariant();
    }
}
