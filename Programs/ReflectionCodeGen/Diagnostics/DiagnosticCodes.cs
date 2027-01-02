namespace AgentEngine.ReflectionCodeGen
{
    /// <summary>
    /// 稳定诊断码。AHT1xxx 归解析/前端，AHT2xxx 归反射/CLI，AHT3xxx 归 TypeScript。
    /// 已发布的码不得复用；新增诊断追加新码。
    /// </summary>
    internal static class DiagnosticCodes
    {
        // 解析与前端（AHT1xxx）
        public const string InvalidArgument = "AHT1001";
        public const string MissingHeader = "AHT1002";
        public const string ClangParseError = "AHT1003";
        public const string MalformedAnnotationOptions = "AHT1004";
        public const string UnknownAnnotationOption = "AHT1005";
        public const string DuplicateAnnotationOption = "AHT1006";
        public const string MissingDeclaration = "AHT1007";
        public const string InvalidBodyInclude = "AHT1008";
        public const string IncompatibleDeclaration = "AHT1009";
        public const string InvalidGeneratedBody = "AHT1010";
        public const string InvalidSourceDeclaration = "AHT1011";
        public const string MissingBodyHeader = "AHT1012";
        public const string DuplicateBodyHeader = "AHT1013";

        // 反射与 CLI（AHT2xxx）
        public const string DuplicateCommand = "AHT2001";
        public const string InvalidCliFlag = "AHT2002";
        public const string InvalidCliDefault = "AHT2003";
        public const string UnsupportedCliType = "AHT2004";
        public const string InvalidCliOption = "AHT2005";
        public const string InvalidReflectionMember = "AHT2006";
        public const string DuplicateReflectedType = "AHT2007";
        public const string InvalidReflectionDeclaration = "AHT2008";
        public const string MissingCliDeclaration = "AHT2009";
        public const string InvalidReflectionBody = "AHT2010";
        public const string UnsupportedStructuredCliType = "AHT2011";
        public const string AmbiguousCliVariant = "AHT2012";

        // TypeScript（AHT3xxx）
        public const string InvalidTypeScriptIdentifier = "AHT3001";
        public const string DuplicateTypeScriptExport = "AHT3002";
        public const string ReservedTypeScriptMember = "AHT3003";
        public const string UnsupportedTypeScriptType = "AHT3004";
        public const string InvalidTypeScriptOverride = "AHT3005";
        public const string TypeScriptExportConflict = "AHT3006";
        public const string DuplicateTypeScriptType = "AHT3007";
        public const string InvalidTypeScriptDefault = "AHT3008";
        public const string InvalidTypeScriptOption = "AHT3009";
        public const string InvalidTypeScriptDeclaration = "AHT3010";
        public const string MissingTypeScriptType = "AHT3011";
        public const string InvalidTypeScriptInheritance = "AHT3012";
        public const string InvalidTypeScriptConstructor = "AHT3013";
        public const string InvalidTypeScriptProperty = "AHT3014";
        public const string InvalidTypeScriptFunction = "AHT3015";
        public const string InvalidTypeScriptExport = "AHT3016";
        public const string AmbiguousTypeScriptVariant = "AHT3017";
        public const string UnsupportedTypeScriptVariant = "AHT3018";
        public const string InvalidTypeScriptInterface = "AHT3019";
        public const string InvalidCancellationTokenUse = "AHT3020";
    }
}
