namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class TypeScriptValidator
    {
        private static bool HasFixedSpanExtent(string NativeType)
        {
            int Open = NativeType.IndexOf('<');
            if (Open < 0)
                return false;
            int Depth = 0;
            for (int Index = Open; Index < NativeType.Length; ++Index)
            {
                char Character = NativeType[Index];
                if (Character == '<')
                    ++Depth;
                else if (Character == '>')
                {
                    if (--Depth == 0)
                        break;
                }
                else if (Character == ',' && Depth == 1)
                    return true;
            }
            return false;
        }

        private static bool IsMulticastDelegate(FSType Type,
            IReadOnlyDictionary<string, FDelegateModel> RegisteredDelegates)
        {
            if (Type.Multicast)
                return true;
            if (Type.NativeType.Contains("TMulticastDelegate<", StringComparison.Ordinal) ||
                Type.ValueType.Contains("TMulticastDelegate<", StringComparison.Ordinal))
                return true;
            if (!Type.External && Type.NativeName != null &&
                RegisteredDelegates.TryGetValue(Type.NativeName, out var Delegate))
                return Delegate.Multicast;
            return false;
        }

        private static bool InheritsVirtualDestructor(FSTSType Type, FSTypeScriptModule Module)
        {
            var Visited = new HashSet<string>(StringComparer.Ordinal) { Type.NativeName };
            string? Base = Type.BaseNativeName;
            while (!string.IsNullOrEmpty(Base) && Visited.Add(Base))
            {
                var Candidate = Module.Types.FirstOrDefault(Item => Item.NativeName == Base);
                if (Candidate == null)
                    break;
                if (Candidate.HasVirtualDestructor)
                    return true;
                Base = Candidate.BaseNativeName;
            }
            return false;
        }

        private static bool InheritsDataMembers(FSTSType Type, FSTypeScriptModule Module)
        {
            var Visited = new HashSet<string>(StringComparer.Ordinal) { Type.NativeName };
            string? Base = Type.BaseNativeName;
            while (!string.IsNullOrEmpty(Base) && Visited.Add(Base))
            {
                var Candidate = Module.Types.FirstOrDefault(Item => Item.NativeName == Base);
                if (Candidate == null)
                    break;
                if (Candidate.Properties.Any(Property => !Property.Static))
                    return true;
                Base = Candidate.BaseNativeName;
            }
            return false;
        }

        private static bool ContainsClassHandle(FSType Type, FSTypeScriptModule Module, HashSet<string> Seen)
        {
            if (Type.Kind == FTSTypeKind.Class)
                return true;
            if (Type.Kind == FTSTypeKind.Struct && Type.NativeName != null && Seen.Add(Type.NativeName))
            {
                var Struct = Module.Types.FirstOrDefault(Candidate =>
                    Candidate.NativeName == Type.NativeName && Candidate.Kind == "Struct");
                if (Struct != null && Struct.Properties.Any(Property => ContainsClassHandle(Property.Type, Module, Seen)))
                    return true;
            }
            foreach (var Child in new[] { Type.Element, Type.Key, Type.Value })
            {
                if (Child != null && ContainsClassHandle(Child, Module, Seen))
                    return true;
            }
            if (Type.Alternatives != null)
                foreach (var Alternative in Type.Alternatives)
                    if (ContainsClassHandle(Alternative, Module, Seen))
                        return true;
            return false;
        }

        private static bool ContainsDelegate(FSType Type)
        {
            if (Type.Kind == FTSTypeKind.Delegate)
                return true;
            return (Type.Element != null && ContainsDelegate(Type.Element)) ||
                   (Type.Key != null && ContainsDelegate(Type.Key)) ||
                   (Type.Value != null && ContainsDelegate(Type.Value)) ||
                   (Type.Alternatives != null && Type.Alternatives.Any(ContainsDelegate));
        }

        private static void CollectRuntimeCategories(FSType Type, HashSet<string> Categories)
        {
            switch (Type.Kind)
            {
                case FTSTypeKind.Monostate:
                    Categories.Add("undefined");
                    break;
                case FTSTypeKind.Optional:
                    Categories.Add("undefined");
                    if (Type.Element != null)
                        CollectRuntimeCategories(Type.Element, Categories);
                    break;
                case FTSTypeKind.Variant:
                    if (Type.Alternatives != null)
                        foreach (var Alternative in Type.Alternatives)
                            CollectRuntimeCategories(Alternative, Categories);
                    break;
                case FTSTypeKind.Boolean:
                    Categories.Add("boolean");
                    break;
                case FTSTypeKind.Integer:
                    Categories.Add(Type.BitSize == 64 ? "bigint" : "number");
                    break;
                case FTSTypeKind.Number:
                    Categories.Add("number");
                    break;
                case FTSTypeKind.String:
                case FTSTypeKind.Enum:
                    Categories.Add("string");
                    break;
                case FTSTypeKind.ByteBuffer:
                    Categories.Add("uint8array");
                    break;
                case FTSTypeKind.Sequence:
                case FTSTypeKind.FixedArray:
                    Categories.Add("array");
                    break;
                case FTSTypeKind.Map:
                    Categories.Add("map");
                    break;
                case FTSTypeKind.Set:
                    Categories.Add("set");
                    break;
                case FTSTypeKind.Struct:
                case FTSTypeKind.Class:
                    Categories.Add("object");
                    if (Type.IsPointer)
                        Categories.Add("null");
                    break;
                case FTSTypeKind.Delegate:
                    Categories.Add("function");
                    break;
                case FTSTypeKind.Void:
                    Categories.Add("void");
                    break;
                case FTSTypeKind.CancellationToken:
                    Categories.Add("object");
                    break;
            }
        }

        private static void ValidateVariant(FSType Type, string Origin, DiagnosticBag Diagnostics)
        {
            if (Type.Alternatives == null || Type.Alternatives.Length == 0)
            {
                Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptVariant,
                    SourceLocation.FromOrigin(Origin),
                    "std::variant requires at least one alternative");
                return;
            }
            var Seen = new Dictionary<string, FSType>(StringComparer.Ordinal);
            foreach (var Alternative in Type.Alternatives)
            {
                if (Alternative.Kind == FTSTypeKind.Void || Alternative.ByteView ||
                    Alternative.Expected || Alternative.UniquePtr)
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptVariant,
                        SourceLocation.FromOrigin(Origin),
                        $"std::variant alternative '{Alternative.NativeType}' is not supported");
                    continue;
                }
                if (Alternative.Kind == FTSTypeKind.Delegate || ContainsDelegate(Alternative))
                {
                    Diagnostics.Error(DiagnosticCodes.UnsupportedTypeScriptVariant,
                        SourceLocation.FromOrigin(Origin),
                        $"delegate variant alternative '{Alternative.NativeType}' is not supported");
                    continue;
                }
                var Categories = new HashSet<string>(StringComparer.Ordinal);
                CollectRuntimeCategories(Alternative, Categories);
                foreach (string Category in Categories.OrderBy(Value => Value, StringComparer.Ordinal))
                {
                    if (Seen.TryGetValue(Category, out var Previous))
                    {
                        Diagnostics.Error(DiagnosticCodes.AmbiguousTypeScriptVariant,
                            SourceLocation.FromOrigin(Origin),
                            $"variant alternatives '{Previous.NativeType}' and '{Alternative.NativeType}' " +
                            $"cannot be distinguished on JS runtime category '{Category}'");
                    }
                    else
                    {
                        Seen.Add(Category, Alternative);
                    }
                }
            }
        }
    }
}
