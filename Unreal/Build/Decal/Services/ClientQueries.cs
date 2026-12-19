using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using Decal.Adapter;
using Mono.Cecil;
using Mono.Cecil.Cil;

namespace Legacy
{
    // Some Decal libraries wrap acclient's native globals in managed readers.
    // Match both the actual native access and the complete method signature.
    public static class ClientQueries
    {
        internal static void Bind(ModuleDefinition module)
        {
            var readers=typeof(ClientQueries).GetMethods(BindingFlags.Static|BindingFlags.Public)
                .Select(module.ImportReference).ToArray();
            foreach(var method in module.GetTypes().SelectMany(t=>t.Methods).Where(m=>m.IsStatic&&m.HasBody))
            {
                var reader=readers.FirstOrDefault(m=>m.Name==method.Name && m.ReturnType.FullName==method.ReturnType.FullName &&
                    m.Parameters.Select(p=>p.ParameterType.FullName).SequenceEqual(method.Parameters.Select(p=>p.ParameterType.FullName)));
                if(reader==null)continue;
                var code=method.Body.Instructions;
                if(method.Name==nameof(CurrentLandblockId))
                {
                    if(!code.Any(i=>(i.Operand as MethodReference)?.FullName=="System.Int32 Decal.Interop.Core.IACHooks::GetPhysicsObjectPtr(System.Int32)") ||
                       !code.Any(i=>i.OpCode==OpCodes.Ldind_I4))continue;
                }
                else if(!code.Any(i=>i.OpCode==OpCodes.Ldsfld && i.Operand is FieldReference field &&
                    field.DeclaringType.FullName=="AcClient.ClientFellowshipSystem" && field.Name=="s_pFellowshipSystem"))continue;
                method.Body=new Mono.Cecil.Cil.MethodBody(method);
                var il=method.Body.GetILProcessor();
                foreach(var p in method.Parameters)il.Emit(OpCodes.Ldarg,p);
                il.Emit(OpCodes.Call,reader);
                il.Emit(OpCodes.Ret);
            }
        }

        public static int CurrentLandblockId()=>CoreManager.Current.Actions.Landcell;
        public static bool IsInFellowship()=>CoreManager.Current.CharacterFilter.InWorld && Snapshot.Leader!=0;
        public static bool IsInFellowship(int id)=>IsInFellowship() && Snapshot.Fellows.ContainsKey(id);
        public static int FellowCount()=>IsInFellowship()?Snapshot.Fellows.Count:0;
        public static Dictionary<int,string> Fellows()=>IsInFellowship()?new Dictionary<int,string>(Snapshot.Fellows):new Dictionary<int,string>();
        public static string Name()=>IsInFellowship()?Snapshot.GroupName:"";
        public static uint LeaderId()=>IsInFellowship()?unchecked((uint)Snapshot.Leader):0;
        public static string LeaderName()=>IsInFellowship() && Snapshot.Fellows.TryGetValue(Snapshot.Leader,out var name)?name:"";
        public static bool IsOpen()=>IsInFellowship() && Snapshot.Open;
        public static bool IsEvenXPSplit()=>IsInFellowship() && Snapshot.EvenShare;
        public static bool IsShareXp()=>IsInFellowship() && Snapshot.ShareXP;
    }
}
