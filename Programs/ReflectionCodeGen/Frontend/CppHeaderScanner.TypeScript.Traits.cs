using System.Text;
using ClangSharp.Interop;
using static ClangSharp.Interop.CXCursorKind;
using static ClangSharp.Interop.CXChildVisitResult;

namespace AgentEngine.ReflectionCodeGen
{
    internal static partial class CppHeaderScanner
    {
        private static unsafe bool HasDeletedDestructor(CXCursor Type) =>
            HasDeletedDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasDeletedDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bDeleted = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor && clang.CXXMethod_isDeleted(Child) != 0)
                    bDeleted = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasDeletedDestructor(Base, Visited))
                        bDeleted = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bDeleted;
        }

        private static unsafe bool HasVirtualDestructor(CXCursor Type) =>
            HasVirtualDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasVirtualDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bVirtual = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor && clang.CXXMethod_isVirtual(Child) != 0)
                    bVirtual = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasVirtualDestructor(Base, Visited))
                        bVirtual = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bVirtual;
        }

        private static unsafe bool HasDeclaredConstructor(CXCursor Type)
        {
            bool bDeclared = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Constructor)
                    bDeclared = true;
                return CXChildVisit_Continue;
            }, default);
            return bDeclared;
        }

        private static unsafe bool HasUsableDefaultConstructor(CXCursor Type) =>
            HasUsableDefaultConstructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasUsableDefaultConstructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return true;
            var Constructors = new List<CXCursor>();
            var Bases = new List<CXCursor>();
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Constructor)
                    Constructors.Add(Child);
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                    Bases.Add(clang.getTypeDeclaration(clang.getCursorType(Child)));
                return CXChildVisit_Continue;
            }, default);
            if (Constructors.Count > 0)
            {
                foreach (var Constructor in Constructors)
                {
                    if (clang.Cursor_getNumArguments(Constructor) != 0 ||
                        clang.CXXMethod_isDeleted(Constructor) != 0)
                        continue;
                    var Access = clang.getCXXAccessSpecifier(Constructor);
                    if (Access != CX_CXXAccessSpecifier.CX_CXXPrivate)
                        return true;
                }
                return false;
            }
            foreach (var Base in Bases)
            {
                if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                    !HasUsableDefaultConstructor(Base, Visited))
                    return false;
            }
            return true;
        }

        private static unsafe bool HasPrivateDestructor(CXCursor Type) =>
            HasPrivateDestructor(Type, new HashSet<CXCursor>());

        private static unsafe bool HasPrivateDestructor(CXCursor Type, HashSet<CXCursor> Visited)
        {
            if (!Visited.Add(Type))
                return false;
            bool bPrivate = false;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_Destructor &&
                    clang.getCXXAccessSpecifier(Child) == CX_CXXAccessSpecifier.CX_CXXPrivate)
                    bPrivate = true;
                else if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind is CXCursor_ClassDecl or CXCursor_StructDecl &&
                        HasPrivateDestructor(Base, Visited))
                        bPrivate = true;
                }
                return CXChildVisit_Continue;
            }, default);
            return bPrivate;
        }

        private static unsafe bool IsAggregateType(CXCursor Type)
        {
            bool bAggregate = true;
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind is CXCursor_Constructor or CXCursor_CXXBaseSpecifier)
                    bAggregate = false;
                else if (Child.Kind == CXCursor_CXXMethod && clang.CXXMethod_isVirtual(Child) != 0)
                    bAggregate = false;
                else if (Child.Kind == CXCursor_FieldDecl &&
                    clang.getCXXAccessSpecifier(Child) != CX_CXXAccessSpecifier.CX_CXXPublic)
                    bAggregate = false;
                return CXChildVisit_Continue;
            }, default);
            return bAggregate;
        }

        private static unsafe bool HasFinalAttribute(CXCursor Cursor)
        {
            bool bFinal = false;
            Cursor.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXFinalAttr)
                    bFinal = true;
                return CXChildVisit_Continue;
            }, default);
            return bFinal;
        }

        private static CXCursor_ExceptionSpecificationKind ExceptionSpecification(CXCursor Method) =>
            (CXCursor_ExceptionSpecificationKind)clang.getCursorExceptionSpecificationType(Method);

        // noexcept(false) 允许生成可能抛出的 override；其余计算式无法可靠求值时拒绝。
        private static string? ComputedNoexceptExpression(CXCursor Method, CXTranslationUnit Unit)
        {
            var Tokens = Unit.Tokenize(Method.Extent);
            try
            {
                for (int Index = 0; Index + 1 < Tokens.Length; ++Index)
                {
                    if (GetSpelling(Tokens[Index].GetSpelling(Unit)) != "noexcept")
                        continue;
                    if (GetSpelling(Tokens[Index + 1].GetSpelling(Unit)) != "(")
                        continue;
                    var Expression = new StringBuilder();
                    int Depth = 0;
                    for (int Inner = Index + 1; Inner < Tokens.Length; ++Inner)
                    {
                        string Text = GetSpelling(Tokens[Inner].GetSpelling(Unit));
                        if (Text == "(")
                        {
                            if (Depth++ > 0)
                                Expression.Append('(');
                        }
                        else if (Text == ")")
                        {
                            if (--Depth == 0)
                                break;
                            Expression.Append(')');
                        }
                        else
                            Expression.Append(Text);
                    }
                    return Expression.ToString();
                }
            }
            finally
            {
                Unit.DisposeTokens(Tokens);
            }
            return null;
        }

        // 用于跨继承层匹配同名同签名的虚覆盖：参数按规范化类型比较，返回类型不参与。
        private static unsafe string MethodKey(CXCursor Method)
        {
            var Parts = new List<string> { GetSpelling(Method.Spelling) };
            for (uint Index = 0; Index < clang.Cursor_getNumArguments(Method); ++Index)
            {
                var Argument = clang.Cursor_getArgument(Method, Index);
                Parts.Add(FSTSSignatureKey.NormalizeSignatureType(Canonical(clang.getCursorType(Argument))));
            }
            Parts.Add(clang.CXXMethod_isConst(Method) != 0 ? "const" : "");
            var Ref = clang.Type_getCXXRefQualifier(clang.getCursorType(Method));
            Parts.Add(Ref == CXRefQualifierKind.CXRefQualifier_LValue ? "&" :
                Ref == CXRefQualifierKind.CXRefQualifier_RValue ? "&&" : "");
            return string.Join("|", Parts);
        }

        // 收集类自身与继承链中仍未覆盖的纯虚方法，返回需要由 TSOverride 显式覆盖的签名。
        private static unsafe void CollectPureVirtuals(CXCursor Type, HashSet<string> Overrides,
            List<FSTSPureVirtual> Pending)
        {
            var Declared = new List<CXCursor>();
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXMethod)
                    Declared.Add(Child);
                return CXChildVisit_Continue;
            }, default);
            foreach (var Method in Declared)
            {
                string Key = MethodKey(Method);
                if (clang.CXXMethod_isPureVirtual(Method) != 0 && !Overrides.Contains(Key))
                    Pending.Add(new FSTSPureVirtual(Key, GetSpelling(Method.Spelling)));
            }
            var Next = new HashSet<string>(Overrides, StringComparer.Ordinal);
            foreach (var Method in Declared)
                Next.Add(MethodKey(Method));
            Type.VisitChildren((Child, _, _) =>
            {
                if (Child.Kind == CXCursor_CXXBaseSpecifier)
                {
                    var Base = clang.getTypeDeclaration(clang.getCursorType(Child));
                    if (Base.Kind == CXCursor_ClassDecl || Base.Kind == CXCursor_StructDecl)
                        CollectPureVirtuals(Base, Next, Pending);
                }
                return CXChildVisit_Continue;
            }, default);
        }
    }
}
