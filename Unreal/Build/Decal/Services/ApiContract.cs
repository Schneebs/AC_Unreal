using System;
using System.Collections.Generic;
using System.Linq;
using Mono.Cecil;

// Compare the CLR member signature, including inherited members and generic
// arity. Cecil formats definitions and references to generic methods differently.
internal sealed class ApiContract
{
    readonly Dictionary<string,TypeDefinition> types;
    internal ApiContract(ModuleDefinition module)
    {
        types=module.GetTypes().Where(t=>t.IsPublic || t.IsNestedPublic).ToDictionary(t=>t.FullName);
    }

    static string TypeName(TypeReference type)
    {
        if(type is ByReferenceType byref)return TypeName(byref.ElementType)+"&";
        if(type is PointerType pointer)return TypeName(pointer.ElementType)+"*";
        if(type is ArrayType array)return TypeName(array.ElementType)+"["+String.Join(",",array.Dimensions)+"]";
        if(type is GenericInstanceType generic)
            return generic.ElementType.FullName+"<"+String.Join(",",generic.GenericArguments.Select(TypeName))+">";
        if(type is GenericParameter parameter)
            return (parameter.Type==GenericParameterType.Method?"!!":"!")+parameter.Position;
        return type.FullName;
    }

    public bool HasType(TypeReference reference){return types.ContainsKey(reference.FullName);}

    bool Matches(MemberReference reference,TypeDefinition type)
    {
        if(reference is FieldReference field)
            return type.Fields.Any(f=>(f.IsPublic || f.IsFamily) && f.Name==field.Name && TypeName(f.FieldType)==TypeName(field.FieldType));
        if(!(reference is MethodReference method))return false;
        return type.Methods.Any(m=>(m.IsPublic || m.IsFamily) && m.Name==method.Name &&
            m.HasThis==method.HasThis && m.GenericParameters.Count==method.GenericParameters.Count &&
            TypeName(m.ReturnType)==TypeName(method.ReturnType) &&
            m.Parameters.Select(p=>TypeName(p.ParameterType)).SequenceEqual(method.Parameters.Select(p=>TypeName(p.ParameterType))));
    }

    public bool HasMember(MemberReference reference)
    {
        var parent=reference.DeclaringType.GetElementType();
        while(parent!=null && types.TryGetValue(parent.FullName,out var type))
        {
            if(Matches(reference,type))return true;
            if(reference.Name==".ctor")return false;
            parent=type.BaseType?.GetElementType();
        }
        return false;
    }
}
